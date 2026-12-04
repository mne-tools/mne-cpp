//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    mne_acq_bench: performance suite of the acquisition library.
 *
 * Measures the per-call cost of the stream protocol, commit-to-wake latency, sustained ring throughput over a
 * channel sweep and the converters, and writes a table and optionally a JSON report. The measured code is
 * standard C++ against the mne_acq API only, so the tool also builds against an older mne_acq for A/B runs.
 * With --soak it runs sources by URI at their nominal rate instead and checks every sample (acq_soak.h); with
 * --latency it measures the amplifier-to-output latency of an engine graph (acq_latency.h, builds with mne_engine).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/acq.h>
#include <mne/base/base.h>
#if defined(MNE_ACQ_BENCH_RECORDING) // the standalone A/B build has no FIFF bridge
#include <mne/acq/fiff/acq_fiff.h>
#endif
#include "acq_soak.h"
#if defined(MNE_ACQ_BENCH_ENGINE) // the standalone A/B build has no engine
#include "acq_latency.h"
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <print>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifndef MNE_CPP_VERSION // set by the MNE-CPP build; absent in the standalone A/B build (scripts/ci/acq_bench)
#define MNE_CPP_VERSION "standalone"
#endif

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

namespace
{
using Clock = std::chrono::steady_clock;

/** What one stream run moved: the oracle of a paced run, whose sample count follows from its rate and duration. */
struct StreamCounts
{
    std::uint64_t samples = 0; /**< Samples per channel the consumer received (the recorder wrote). */
    std::uint64_t blocks = 0;  /**< Blocks the producer wrote. */
    std::uint64_t lost = 0;    /**< Samples the consumer's reader (the recorder) lost. */
};

struct Metric
{
    std::string name;
    double value = 0.0;
    const char* unit = "";
    bool higherIsBetter = false;
    double target = 0.0;                               /**< Performance target, 0 if none; a minimum if higherIsBetter, else a maximum. */
    std::optional<StreamCounts> counts = std::nullopt; /**< What the run moved, for rows of a single stream run. */
};

struct Settings
{
    bool quick = false;
    int repeats = 3;
    double pacedSeconds = 0.0;     /**< Duration of each paced run; 0 = 2 s with --quick, else 10 s. */
    std::vector<std::string> rows; /**< Name prefixes of the rows to measure; empty = all. */
};

/** @return Whether --rows selects one of the rows @p names, which one measurement yields. */
bool wanted(const Settings& s, std::initializer_list<std::string_view> names)
{
    return s.rows.empty() || std::ranges::any_of(names, [&s](std::string_view name) {
               return std::ranges::any_of(s.rows, [name](const std::string& prefix) { return name.starts_with(prefix); });
           });
}

double secondsSince(Clock::time_point start)
{
    return std::chrono::duration<double>(Clock::now() - start).count();
}

std::int64_t nowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
}

StreamInfo streamInfo(std::size_t channels, SampleFormat format, SampleLayout layout = SampleLayout::Interleaved,
                      StreamDirection direction = StreamDirection::Input)
{
    StreamInfo info;
    info.name = "bench";
    info.format = format;
    info.layout = layout;
    info.direction = direction;
    info.sfreq = 1000.0;
    for (std::size_t c = 0; c < channels; ++c) {
        StreamChannelInfo ch;
        ch.name = "ch" + std::to_string(c);
        ch.scale = 1e-6;
        ch.offset = 0.5;
        info.channels.push_back(ch);
    }
    return info;
}

SampleStreamOptions ringOptions(std::size_t capacity)
{
    SampleStreamOptions options;
    options.capacitySamples = capacity;
    options.lockMemory = false;
    return options;
}

/**
 * Shortest time of @p call over @p trials trials of @p calls calls each, in seconds per call. Interrupts and core
 * migrations only ever add time, so the minimum is the stable estimate of the cost itself.
 */
template<typename Call>
double minSecondsPerCall(int trials, int calls, Call call)
{
    double best = 1e300;
    for (int t = 0; t < trials; ++t) {
        const auto start = Clock::now();
        for (int i = 0; i < calls; ++i) {
            call();
        }
        best = std::min(best, secondsSince(start) / calls);
    }
    return best;
}

/** Best of the repeats: the least disturbed run, which is what a regression check compares. */
template<typename Measure>
double best(const Settings& settings, bool higherIsBetter, Measure measure)
{
    double result = measure();
    for (int r = 1; r < settings.repeats && result >= 0.0; ++r) {
        const double v = measure();
        result = v < 0.0 ? v : (higherIsBetter ? std::max(result, v) : std::min(result, v)); // a loss is never hidden
    }
    return result;
}

/** ns per beginWrite + commit + @p readers x (acquire + release), one thread, one-sample blocks. */
double opCost(int readers, int ops)
{
    auto writer = StreamWriter::create(streamInfo(1, SampleFormat::Float32), ringOptions(4096));
    std::vector<StreamReader> all;
    all.reserve(static_cast<std::size_t>(readers));
    for (int i = 0; i < readers; ++i) {
        all.push_back(std::move(writer->stream().reader(StreamReader::ReadMode::Lossless).value()));
    }
    return 1e9 * minSecondsPerCall(50, ops / 50, [&] {
               static_cast<void>(writer->beginWrite(1));
               writer->commit(1);
               for (StreamReader& reader : all) {
                   auto view = reader.acquire(1, 0ns);
                   static_cast<void>(reader.release(*view));
               }
           });
}

/** CPUs of a producer and its consumer thread; -1 = wherever the scheduler puts them. */
using CpuPair = std::array<int, 2>;
constexpr CpuPair kUnpinned{-1, -1};

/** Pins the calling thread to @p cpu, unless it is -1. */
void pinTo(int cpu)
{
    if (cpu >= 0) {
        const auto c = static_cast<unsigned>(cpu);
        static_cast<void>(pin_this_thread(std::span<const unsigned>(&c, 1)));
    }
}

/** @return Two CPUs of NUMA node 0, the ring's node, or nothing where threads cannot be pinned (macOS). */
std::optional<CpuPair> pinnablePair()
{
    const auto cpus = numa_node_cpus(0);
    if (!cpus || cpus->size() < 2) {
        return std::nullopt;
    }
    // The last two: CPU 0 takes most interrupts.
    const CpuPair pair{static_cast<int>((*cpus)[cpus->size() - 1]), static_cast<int>((*cpus)[cpus->size() - 2])};
    bool pinned = false;
    std::thread([&] {
        const auto c = static_cast<unsigned>(pair[0]);
        pinned = pin_this_thread(std::span<const unsigned>(&c, 1)).ok();
    }).join();
    return pinned ? std::optional<CpuPair>(pair) : std::nullopt;
}

/** Runs @p body on a fresh thread, so pinning it leaves the calling thread alone. */
template<typename Body>
auto onOwnThread(Body body)
{
    decltype(body()) result{};
    std::thread([&] { result = body(); }).join();
    return result;
}

/**
 * Commit-to-consume latency: the producer commits one sample carrying its commit time every 50 us; the consumer
 * subtracts it from the time it returned from acquire(). Input: a reader in @p mode; output: the device's gating
 * reader. The calling thread produces. @return p50, p99, p99.9 in ns.
 */
std::array<double, 3> wakeLatency(StreamReader::ReadMode mode, int commits, StreamDirection direction = StreamDirection::Input,
                                  CpuPair cpus = kUnpinned)
{
    pinTo(cpus[0]);
    auto writer = StreamWriter::create(streamInfo(2, SampleFormat::Int32, SampleLayout::Interleaved, direction),
                                       ringOptions(65536));
    StreamReaderOptions options;
    options.gating = direction == StreamDirection::Output;
    auto reader = writer->stream().reader(mode, options);
    std::vector<std::int64_t> latencies;
    latencies.reserve(static_cast<std::size_t>(commits));
    std::thread consumer([&] {
        pinTo(cpus[1]);
        for (int i = 0; i < commits; ++i) {
            auto view = reader->acquire(1, 5s, 1);
            const std::int64_t woke = nowNs();
            if (!view) {
                return;
            }
            std::int32_t words[2] = {};
            std::memcpy(&words[0], view->part(0).at(0, 0), sizeof(std::int32_t));
            std::memcpy(&words[1], view->part(0).at(1, 0), sizeof(std::int32_t));
            const std::int64_t stamp =
                (static_cast<std::int64_t>(words[0]) << 32) | static_cast<std::int64_t>(static_cast<std::uint32_t>(words[1]));
            latencies.push_back(woke - stamp);
            static_cast<void>(reader->release(*view));
        }
    });
    for (int i = 0; i < commits; ++i) {
        const auto due = Clock::now() + 50us;
        while (Clock::now() < due) {
        }
        auto view = writer->beginWrite(1, 5s);
        if (!view) {
            break;
        }
        const std::int64_t stamp = nowNs();
        const auto hi = static_cast<std::int32_t>(stamp >> 32);
        const auto lo = static_cast<std::int32_t>(static_cast<std::uint32_t>(stamp & 0xFFFFFFFF));
        std::memcpy(view->part(0).at(0, 0), &hi, sizeof(hi));
        std::memcpy(view->part(0).at(1, 0), &lo, sizeof(lo));
        writer->commit(1);
    }
    writer->finish();
    consumer.join();
    std::sort(latencies.begin(), latencies.end());
    const auto at = [&](double q) {
        return latencies.empty() ? 0.0 : static_cast<double>(latencies[static_cast<std::size_t>(q * static_cast<double>(latencies.size() - 1))]);
    };
    return {at(0.5), at(0.99), at(0.999)};
}

/** How a stream run fills the ring. */
enum class Feed : std::uint8_t
{
    Copy,  /**< The producer writes through beginWrite()/commit(), like a USB or network backend. */
    Dma,   /**< A card thread writes granted space of an adopted buffer; the driver commits what it reports. */
    Output /**< The application writes an output stream; the device's gating reader consumes it. */
};

struct StreamCase
{
    std::size_t channels = 1;
    SampleFormat format = SampleFormat::Int16;
    Feed feed = Feed::Copy;
    bool display = false;        /**< Also attach a Latest reader polling the newest second, as a display does. */
    double rate = 0.0;           /**< Samples per second and channel; 0 = as fast as the consumer takes them. */
    std::uint64_t bytes = 0;     /**< Data to move. */
    SampleStreamOptions options; /**< Ring knobs; capacitySamples 0 = max(65536, 16 blocks). */
    CpuPair cpus = kUnpinned;    /**< Producer (the calling thread) and consumer CPUs. */
};

/** One page of an adopted DMA buffer; a vector of them is page-aligned and contiguous. */
struct alignas(4096) Page
{
    std::array<std::byte, 4096> bytes;
};

struct StreamResult
{
    double gigabytesPerSecond = -1.0; /**< -1 if a sample was lost, corrupted or not delivered. */
    double cpuSecondsPerGigabyte = 0.0;
    StreamCounts counts;
};

/**
 * Moves @p c.bytes through one ring into a consumer that checks every byte. Unpaced runs gate the producer on the
 * consumer, so nothing may be lost and the number is the end-to-end rate; paced runs do not, as a live device
 * cannot wait, so the rate shows whether the consumer keeps up.
 */
StreamResult streamThroughput(const StreamCase& c)
{
    const std::size_t frame = c.channels * bytes_per_sample(c.format);
    const std::size_t block =
        c.rate > 0.0 ? std::bit_floor(std::max<std::size_t>(1, static_cast<std::size_t>(c.rate / 1000.0)))
                     : std::bit_floor(std::max<std::size_t>(1, 65536 / frame));
    SampleStreamOptions options = c.options;
    if (options.capacitySamples == 0) {
        options.capacitySamples = std::max<std::size_t>(65536, 16 * block);
    }
    const std::size_t capacity = std::bit_ceil(options.capacitySamples);
    std::vector<Page> dmaPages;
    std::byte* dmaBuffer = nullptr;
    if (c.feed == Feed::Dma) {
        dmaPages.resize((capacity * frame + sizeof(Page) - 1) / sizeof(Page));
        dmaBuffer = dmaPages.front().bytes.data();
        options.external.data = dmaBuffer;
        options.external.bytes = capacity * frame;
    }
    const StreamDirection direction = c.feed == Feed::Output ? StreamDirection::Output : StreamDirection::Input;
    auto writer = StreamWriter::create(streamInfo(c.channels, c.format, SampleLayout::Interleaved, direction), options);
    if (!writer) {
        return {};
    }
    StreamReaderOptions consumerOptions;
    consumerOptions.gating = c.rate <= 0.0 || c.feed == Feed::Output;
    auto reader = writer->stream().reader(StreamReader::ReadMode::Lossless, consumerOptions);
    auto display = writer->stream().reader(StreamReader::ReadMode::Latest);
    const std::uint64_t total = std::max<std::uint64_t>(c.bytes / frame / block, 1) * block;
    // Every byte of sample s is fillByte(s), so the consumer can check what it reads without a reference copy.
    const auto fillByte = [block](std::uint64_t s) {
        return static_cast<std::uint8_t>((s / block) % 251 + 1);
    };
    std::uint64_t byteSum = 0;
    std::uint64_t wrong = 0;
    std::uint64_t received = 0;
    std::uint64_t blocks = 0;
    pinTo(c.cpus[0]);
    std::thread consumer([&] {
        pinTo(c.cpus[1]);
        while (true) {
            auto view = reader->acquire(1, 5s);
            if (!view) {
                return;
            }
            std::uint64_t s = view->firstSample();
            for (std::size_t p = 0; p < view->partCount(); ++p) {
                const SampleBlockReadPart& part = view->part(p);
                const auto* bytes = reinterpret_cast<const std::uint8_t*>(part.data);
                std::uint64_t sum = 0;
                for (std::size_t k = 0; k < part.samples * frame; ++k) {
                    sum += bytes[k];
                }
                for (std::size_t i = 0; i < part.samples; ++i, ++s) {
                    wrong += bytes[i * frame] != fillByte(s) || bytes[i * frame + frame - 1] != fillByte(s) ? 1U : 0U;
                }
                byteSum += sum;
            }
            received += view->sampleCount();
            static_cast<void>(reader->release(*view));
        }
    });
    std::atomic<bool> producing{true};
    std::thread viewer;
    if (c.display) {
        viewer = std::thread([&] {
            const auto window = static_cast<std::size_t>(c.rate > 0.0 ? c.rate : 1000.0);
            while (producing.load(std::memory_order_acquire)) {
                if (auto view = display->acquire(1, 20ms, window)) {
                    static_cast<void>(display->release(*view));
                }
                std::this_thread::sleep_for(16ms);
            }
        });
    }

    std::uint64_t expectedSum = 0;
    const auto start = Clock::now();
    const std::clock_t cpuStart = std::clock();
    if (c.feed == Feed::Dma) {
        constexpr std::uint64_t kInFlight = 8; // blocks the card may have granted at once, like its notify queue
        std::atomic<std::uint64_t> granted{0};
        std::atomic<std::uint64_t> written{0};
        std::thread card([&] {
            std::uint64_t w = 0;
            while (w < total) {
                const std::uint64_t g = granted.load(std::memory_order_acquire);
                if (g == w) {
                    std::this_thread::yield();
                    continue;
                }
                for (; w < g; w += block) {
                    std::memset(dmaBuffer + (w & (capacity - 1)) * frame, fillByte(w), block * frame);
                }
                written.store(w, std::memory_order_release);
            }
        });
        std::uint64_t g = 0;
        std::uint64_t committed = 0;
        while (committed < total) {
            while (g < total && g - committed < kInFlight * block && writer->grant(block).ok()) {
                g += block;
                ++blocks;
                granted.store(g, std::memory_order_release);
            }
            const std::uint64_t done = written.load(std::memory_order_acquire);
            if (done > committed) {
                writer->commit(static_cast<std::size_t>(done - committed));
                committed = done;
            } else {
                std::this_thread::yield();
            }
        }
        card.join();
        for (std::uint64_t s = 0; s < total; s += block) {
            expectedSum += static_cast<std::uint64_t>(fillByte(s)) * block * frame;
        }
    } else {
        for (std::uint64_t written = 0; written < total; written += block) {
            if (c.rate > 0.0) {
                std::this_thread::sleep_until(start + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(static_cast<double>(written) / c.rate)));
            }
            auto view = writer->beginWrite(block, 10s);
            if (!view) {
                break;
            }
            for (std::size_t p = 0; p < view->partCount(); ++p) {
                std::memset(view->part(p).data, fillByte(written), view->part(p).samples * frame);
            }
            writer->commit(block);
            ++blocks;
            expectedSum += static_cast<std::uint64_t>(fillByte(written)) * block * frame;
        }
    }
    writer->finish();
    consumer.join();
    const double s = secondsSince(start);
    const double cpu = static_cast<double>(std::clock() - cpuStart) / CLOCKS_PER_SEC;
    producing.store(false, std::memory_order_release);
    if (viewer.joinable()) {
        viewer.join();
    }
    const SampleStreamStats producer = writer->stream().stats();
    StreamResult result;
    result.counts = {received, blocks, reader->stats().lost};
    if (received != total || result.counts.lost != 0 || wrong != 0 || byteSum != expectedSum || producer.underrun != 0) {
        return result;
    }
    const double gigabytes = static_cast<double>(total * frame) / 1e9;
    result.gigabytesPerSecond = gigabytes / s;
    result.cpuSecondsPerGigabyte = cpu / gigabytes;
    return result;
}

#if defined(MNE_ACQ_BENCH_RECORDING)
struct RecordResult
{
    double ratePerChannel = -1.0; /**< Producer rate in kS/s per channel; -1 if the recorder lost a sample. */
    double producerGigabytesPerSecond = 0.0;
    double diskMegabytesPerSecond = 0.0; /**< Bytes the recorder wrote per second until everything was on disk. */
    StreamCounts counts;
};

/**
 * Records a stream to a temporary FIFF file while a producer fills it. Paced runs (@p rate > 0) must record every
 * sample at the full rate; unpaced runs push @p bytes as fast as the ring allows, so they show that the recorder's
 * reader never slows the producer and how fast the recorder writes.
 */
/** A new directory in the system's temporary directory, removed with everything in it at the end of the scope. */
class TemporaryDir
{
public:
    TemporaryDir()
    {
        std::random_device random;
        std::error_code error;
        const std::filesystem::path base = std::filesystem::temp_directory_path(error);
        for (int attempt = 0; !error && attempt < 16; ++attempt) {
            const std::filesystem::path candidate = base / ("mne_acq_bench_" + std::to_string(random()));
            if (std::filesystem::create_directory(candidate, error)) {
                m_path = candidate;
                return;
            }
        }
    }
    ~TemporaryDir()
    {
        std::error_code error;
        if (!m_path.empty())
            std::filesystem::remove_all(m_path, error);
    }
    TemporaryDir(const TemporaryDir&) = delete;
    TemporaryDir& operator=(const TemporaryDir&) = delete;

    bool isValid() const
    {
        return !m_path.empty();
    }
    std::filesystem::path filePath(const std::string& name) const
    {
        return m_path / name;
    }

private:
    std::filesystem::path m_path;
};

RecordResult recordRun(std::size_t channels, SampleFormat format, double rate, std::uint64_t bytes)
{
    TemporaryDir dir;
    StreamInfo info = streamInfo(channels, format);
    for (StreamChannelInfo& ch : info.channels) {
        ch.offset = 0.0; // native samples, no physical conversion
    }
    info.sfreq = rate > 0.0 ? rate : 1000.0;
    const std::size_t frame = channels * bytes_per_sample(format);
    const std::size_t block = rate > 0.0 ? std::bit_floor(std::max<std::size_t>(1, static_cast<std::size_t>(rate / 1000.0)))
                                         : std::bit_floor(std::max<std::size_t>(1, 65536 / frame));
    auto writer = StreamWriter::create(info, ringOptions(std::max<std::size_t>(65536, 2 * static_cast<std::size_t>(rate))));
    if (!writer || !dir.isValid()) {
        return {};
    }
    FIFFRecorderOptions options;
    options.bufferSamples = rate > 0.0 ? static_cast<std::size_t>(rate / 4.0) : 16 * block;
    auto recorder = FIFFRecorder::start(writer->stream(), utf8_from_path(dir.filePath("bench_raw.fif")), options);
    if (!recorder) {
        return {};
    }
    const std::uint64_t total = std::max<std::uint64_t>(bytes / frame / block, 1) * block;
    RecordResult result;
    const auto start = Clock::now();
    for (std::uint64_t written = 0; written < total; written += block) {
        if (rate > 0.0) {
            std::this_thread::sleep_until(start + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(static_cast<double>(written) / rate)));
        }
        auto view = writer->beginWrite(block);
        if (!view) {
            return {};
        }
        for (std::size_t p = 0; p < view->partCount(); ++p) {
            std::memset(view->part(p).data, static_cast<int>(written % 251), view->part(p).samples * frame);
        }
        writer->commit(block);
        ++result.counts.blocks;
    }
    const double produced = secondsSince(start);
    writer->finish();
    if (!recorder->stop().ok()) {
        return {};
    }
    const double recorded = secondsSince(start);
    const FIFFRecorderStats stats = recorder->stats();
    result.counts.samples = stats.samples;
    result.counts.lost = stats.lost;
    result.producerGigabytesPerSecond = static_cast<double>(total * frame) / 1e9 / produced;
    result.diskMegabytesPerSecond = static_cast<double>(stats.bytes) / 1e6 / recorded;
    if (stats.samples == total && (rate <= 0.0 || stats.lost == 0)) {
        result.ratePerChannel = static_cast<double>(total) / produced / 1e3;
    }
    return result;
}
#endif

/** decode() of a 64 x 4096 interleaved block into a column-major T matrix. @return G output elements/s. */
template<typename T>
double decodeRate(SampleFormat format, int trials)
{
    constexpr std::size_t kChannels = 64;
    constexpr std::size_t kBlock = 4096;
    auto writer = StreamWriter::create(streamInfo(kChannels, format), ringOptions(8 * kBlock));
    auto reader = writer->stream().reader(StreamReader::ReadMode::Lossless);
    auto in = writer->beginWrite(kBlock);
    for (std::size_t p = 0; p < in->partCount(); ++p) {
        std::memset(in->part(p).data, 1, in->part(p).samples * kChannels * bytes_per_sample(format));
    }
    writer->commit(kBlock);
    auto view = reader->acquire(kBlock, 0ns);
    std::vector<T> out(kChannels * kBlock);
    const auto target = StridedMatrixRef<T>::columnMajor(out.data(), kChannels, kBlock);
    const double rate = static_cast<double>(kChannels * kBlock) / 1e9 /
        minSecondsPerCall(trials, 4, [&] { static_cast<void>(decode(*view, target)); });
    static_cast<void>(reader->release(*view));
    return rate;
}

/** encode() of a column-major float 64 x 4096 block into an output stream. @return G input elements/s. */
double encodeRate(SampleFormat format, int trials)
{
    constexpr std::size_t kChannels = 64;
    constexpr std::size_t kBlock = 4096;
    auto writer = StreamWriter::create(streamInfo(kChannels, format, SampleLayout::Interleaved, StreamDirection::Output),
                                       ringOptions(8 * kBlock));
    std::vector<float> in(kChannels * kBlock, 0.25F);
    const auto source = StridedMatrixRef<const float>::columnMajor(in.data(), kChannels, kBlock);
    auto view = writer->beginWrite(kBlock);
    return static_cast<double>(kChannels * kBlock) / 1e9 /
        minSecondsPerCall(trials, 4, [&] { static_cast<void>(encode(source, *view)); });
}

std::vector<Metric> run(const Settings& s)
{
    std::vector<Metric> metrics;
    const int ops = s.quick ? 200000 : 2000000;
    for (const int readers : {1, 2, 4, 8}) {
        const std::string name = "op_cost_" + std::to_string(readers) + "_readers";
        if (wanted(s, {name})) {
            metrics.push_back({name, best(s, false, [&] { return opCost(readers, ops); }), "ns", false});
        }
    }
    const int commits = s.quick ? 2000 : 20000;
    const struct
    {
        StreamReader::ReadMode mode;
        const char* name;
    } modes[] = {{StreamReader::ReadMode::LowLatency, "spin"}, {StreamReader::ReadMode::Lossless, "block"}};
    for (const auto& m : modes) {
        const std::string prefix = std::string("wake_") + m.name + "_";
        if (!wanted(s, {prefix + "p50", prefix + "p99", prefix + "p999"})) {
            continue;
        }
        std::array<double, 3> bestLatency{1e18, 1e18, 1e18};
        for (int r = 0; r < s.repeats; ++r) {
            const auto l = wakeLatency(m.mode, commits);
            for (std::size_t i = 0; i < 3; ++i) {
                bestLatency[i] = std::min(bestLatency[i], l[i]);
            }
        }
        metrics.push_back({prefix + "p50", bestLatency[0], "ns", false});
        metrics.push_back({prefix + "p99", bestLatency[1], "ns", false, m.mode == StreamReader::ReadMode::LowLatency ? 50000.0 : 0.0});
        metrics.push_back({prefix + "p999", bestLatency[2], "ns", false});
    }
    if (wanted(s, {"wake_output_p50", "wake_output_p99", "wake_output_p999"})) {
        std::array<double, 3> output{1e18, 1e18, 1e18};
        for (int r = 0; r < s.repeats; ++r) {
            const auto l = wakeLatency(StreamReader::ReadMode::LowLatency, commits, StreamDirection::Output);
            for (std::size_t i = 0; i < 3; ++i) {
                output[i] = std::min(output[i], l[i]);
            }
        }
        metrics.push_back({"wake_output_p50", output[0], "ns", false});
        metrics.push_back({"wake_output_p99", output[1], "ns", false});
        metrics.push_back({"wake_output_p999", output[2], "ns", false});
    }
    // Pinned producer and consumer on the ring's NUMA node: no migration, so no cold caches after a move.
    const std::optional<CpuPair> pair = pinnablePair();
    if (pair && wanted(s, {"wake_spin_pinned_p50", "wake_spin_pinned_p99", "wake_spin_pinned_p999"})) {
        std::array<double, 3> pinned{1e18, 1e18, 1e18};
        for (int r = 0; r < s.repeats; ++r) {
            const auto l = onOwnThread([&] {
                return wakeLatency(StreamReader::ReadMode::LowLatency, commits, StreamDirection::Input, *pair);
            });
            for (std::size_t i = 0; i < 3; ++i) {
                pinned[i] = std::min(pinned[i], l[i]);
            }
        }
        metrics.push_back({"wake_spin_pinned_p50", pinned[0], "ns", false});
        metrics.push_back({"wake_spin_pinned_p99", pinned[1], "ns", false, 50000.0});
        metrics.push_back({"wake_spin_pinned_p999", pinned[2], "ns", false});
    }
    const std::uint64_t bytes = s.quick ? (std::uint64_t(256) << 20) : (std::uint64_t(4) << 30);
    // Best of several shorter streams: a stream is two threads, and one slow placement must not set the value.
    Settings streams = s;
    streams.repeats = 8 * s.repeats;
    const auto gbps = [&](const StreamCase& c) {
        return best(streams, true, [&] { return streamThroughput(c).gigabytesPerSecond; });
    };
    const auto ring = [&](const std::string& name, const StreamCase& c) {
        if (wanted(s, {name})) {
            metrics.push_back({name, gbps(c), "GB/s", true});
        }
    };
    for (const std::size_t channels : {1U, 64U, 1024U, 4096U}) {
        ring("ring_int16_" + std::to_string(channels) + "_ch", {channels, SampleFormat::Int16, Feed::Copy, false, 0.0, bytes / 8, {}});
    }

    // Ring knobs on the 1,024-channel stream.
    SampleStreamOptions knob;
    knob.lockMemory = true;
    ring("ring_int16_1024_ch_locked", {1024, SampleFormat::Int16, Feed::Copy, false, 0.0, bytes / 8, knob});
    knob = {};
    knob.mirror = false;
    ring("ring_int16_1024_ch_unmirrored", {1024, SampleFormat::Int16, Feed::Copy, false, 0.0, bytes / 8, knob});
    knob.hugePages = true;
    ring("ring_int16_1024_ch_hugepages", {1024, SampleFormat::Int16, Feed::Copy, false, 0.0, bytes / 8, knob});

    // A digitizer card writing by DMA (4 channels, any rate up to its limit) and an output stream to a device.
    ring("dma_int16_4_ch", {4, SampleFormat::Int16, Feed::Dma, false, 0.0, bytes / 8, {}});
    ring("output_float32_64_ch", {64, SampleFormat::Float32, Feed::Output, false, 0.0, bytes / 8, {}});

    // 1,000 float32 channels: sustained with a recorder plus a display, and paced at 20 kHz without loss.
    SampleStreamOptions wide;
    wide.capacitySamples = 16384;
    const auto sustainedRun = [&](CpuPair cpus) {
        const StreamCase sustained{1000, SampleFormat::Float32, Feed::Copy, true, 0.0, bytes / 8, wide, cpus};
        StreamResult bestRun{};
        for (int r = 0; r < streams.repeats; ++r) {
            const StreamResult run = onOwnThread([&] { return streamThroughput(sustained); });
            if (r == 0 || run.gigabytesPerSecond < 0.0 || run.gigabytesPerSecond > bestRun.gigabytesPerSecond) {
                bestRun = run;
            }
            if (bestRun.gigabytesPerSecond < 0.0) {
                break; // a loss is never hidden by a later good run
            }
        }
        return bestRun;
    };
    if (wanted(s, {"sustained_float32_1000_ch_2_readers", "cpu_sustained_float32_1000_ch"})) {
        const StreamResult bestSustained = sustainedRun(kUnpinned);
        metrics.push_back({"sustained_float32_1000_ch_2_readers", bestSustained.gigabytesPerSecond, "GB/s", true, 2.0, bestSustained.counts});
        metrics.push_back({"cpu_sustained_float32_1000_ch", bestSustained.cpuSecondsPerGigabyte, "s/GB", false});
    }
    if (pair && wanted(s, {"sustained_float32_1000_ch_pinned"})) {
        const StreamResult pinned = sustainedRun(*pair);
        metrics.push_back({"sustained_float32_1000_ch_pinned", pinned.gigabytesPerSecond, "GB/s", true, 2.0, pinned.counts});
    }

    // Paced rate sweep, all without loss: a 64-channel EEG at 1 kHz, 1,000 channels at 20 kHz, and a 4-channel
    // digitizer at 62.5 MHz (250 MS/s aggregate).
    const double pacedSeconds = s.pacedSeconds > 0.0 ? s.pacedSeconds : (s.quick ? 2.0 : 10.0);
    const auto paced = [&](const char* name, std::size_t channels, SampleFormat format, double rate, bool display,
                           const SampleStreamOptions& options) {
        if (!wanted(s, {name})) {
            return;
        }
        const double bytesPerSecond = rate * static_cast<double>(channels * bytes_per_sample(format));
        const StreamCase c{channels, format, Feed::Copy, display, rate,
                           static_cast<std::uint64_t>(pacedSeconds * bytesPerSecond), options};
        const StreamResult result = streamThroughput(c);
        const double measured = result.gigabytesPerSecond;
        metrics.push_back({name, measured < 0.0 ? -1.0 : measured * 1e9 / bytesPerSecond * rate / 1e3, "kS/s per ch", true,
                           rate / 1e3 * 0.99, result.counts});
    };
    paced("paced_float32_64_ch_1_khz", 64, SampleFormat::Float32, 1000.0, true, {});
    paced("paced_float32_1000_ch_20_khz", 1000, SampleFormat::Float32, 20000.0, true, wide);
    paced("paced_int16_4_ch_62500_khz", 4, SampleFormat::Int16, 62.5e6, false, {});

#if defined(MNE_ACQ_BENCH_RECORDING)
    // Recording to FIFF: 256 channels at 20 kHz must reach the disk without a lost sample; flat out, the
    // recorder's reader must not slow the producer below the ring rate (compare ring_int16_64_ch).
    if (wanted(s, {"record_float32_256_ch_20_khz"})) {
        const RecordResult paced256 = recordRun(256, SampleFormat::Float32, 20000.0,
                                                static_cast<std::uint64_t>(pacedSeconds * 20000.0 * 256 * 4));
        metrics.push_back({"record_float32_256_ch_20_khz", paced256.ratePerChannel, "kS/s per ch", true, 20.0 * 0.99, paced256.counts});
    }
    if (wanted(s, {"record_producer_int16_64_ch", "record_disk_int16_64_ch"})) {
        const RecordResult flatOut = recordRun(64, SampleFormat::Int16, 0.0, bytes / 8);
        metrics.push_back({"record_producer_int16_64_ch", flatOut.producerGigabytesPerSecond, "GB/s", true, 0.0, flatOut.counts});
        metrics.push_back({"record_disk_int16_64_ch", flatOut.diskMegabytesPerSecond, "MB/s", true});
    }
#endif

    const int trials = s.quick ? 50 : 200;
    for (const SampleFormat f : {SampleFormat::Int16, SampleFormat::Int24Packed, SampleFormat::Int32,
                                 SampleFormat::Float32}) {
        const std::string name = "decode_" + std::string(sample_format_name(f)) + "_to_float";
        if (wanted(s, {name})) {
            metrics.push_back({name, best(s, true, [&] { return decodeRate<float>(f, trials); }), "Gelem/s", true});
        }
    }
    if (wanted(s, {"decode_ComplexInt16_to_cfloat"})) {
        metrics.push_back({"decode_ComplexInt16_to_cfloat",
                           best(s, true, [&] { return decodeRate<std::complex<float>>(SampleFormat::ComplexInt16, trials); }),
                           "Gelem/s", true});
    }
    for (const SampleFormat f : {SampleFormat::Int16, SampleFormat::Float32}) {
        const std::string name = "encode_float_to_" + std::string(sample_format_name(f));
        if (wanted(s, {name})) {
            metrics.push_back({name, best(s, true, [&] { return encodeRate(f, trials); }), "Gelem/s", true});
        }
    }
    // A measurement yields all of its rows; only the selected ones are reported
    std::erase_if(metrics, [&s](const Metric& m) { return !wanted(s, {m.name}); });
    return metrics;
}

/** @return The non-empty items of the comma-separated @p text. */
std::vector<std::string> splitList(const std::string& text)
{
    std::vector<std::string> items;
    for (std::size_t begin = 0; begin <= text.size();) {
        const std::size_t end = std::min(text.find(',', begin), text.size());
        if (end > begin) {
            items.push_back(text.substr(begin, end - begin));
        }
        begin = end + 1;
    }
    return items;
}

#if defined(MNE_ACQ_BENCH_ENGINE)
/** Prints a distribution of durations in microseconds. */
void printSummary(std::string_view name, const DurationSummary& s)
{
    const auto us = [](std::chrono::nanoseconds ns) {
        return static_cast<double>(ns.count()) / 1e3;
    };
    std::println("  {:<12} {:>8} x  p50 {:>9.2f}  p99 {:>9.2f}  p99.9 {:>9.2f}  max {:>9.2f} us", name, s.count, us(s.p50), us(s.p99),
                 us(s.p999), us(s.max));
}

/** Runs the latency graph of @p latency, prints its distributions and writes @p json if not empty. @return The exit code. */
int latencyMode(const acqbench::LatencySettings& latency, const std::string& json)
{
    std::println("mne_acq_bench {} (mne_acq {}) engine latency, {} for {} s, block {} at {} Hz, cycle counter: {}", MNE_CPP_VERSION,
                 acq_build_hash(), latency.source, latency.seconds, latency.block, latency.sfreq, CycleClock::hardware() ? "yes" : "no");
    std::fflush(stdout);
    const acqbench::LatencyResult r = acqbench::runLatency(latency);
    std::println("  {} triggers, {} pulses, {} paired, {} missed, {} spurious ({} not written in time, {} committed too late); "
                 "{} blocks, {} over the block budget",
                 r.triggers, r.pulses, r.matched, r.missed, r.spurious, r.lateWrites, r.lateCommits, r.blocks, r.overloads);
    printSummary("end to end", r.endToEnd);
    printSummary("graph", r.graph);
    for (const acqbench::LatencyNodeTiming& node : r.nodes) {
        printSummary(node.id, node.timing);
    }
    for (const std::string& violation : r.violations) {
        std::println("    {}", violation);
    }
    std::fflush(stdout);
    if (!json.empty()) {
        JSONObject report = acqbench::latencyJson(r);
        report.insert("tool", "mne_acq_bench");
        report.insert("mode", "latency");
        report.insert("version", MNE_CPP_VERSION);
        report.insert("build", acq_build_hash());
        report.insert("threads", static_cast<int>(std::thread::hardware_concurrency()));
        std::ofstream file(path_from_utf8(json), std::ios::binary | std::ios::trunc);
        file << JSONDocument(report).to_json();
        if (!file.flush()) {
            Log::critical("Cannot write {}", json);
            return 1;
        }
    }
    if (!r.violations.empty()) {
        Log::critical("The latency run failed");
        return 1;
    }
    return 0;
}
#endif

/** Runs the soak of @p soak, prints a line per run and writes @p json if not empty. @return The exit code. */
int soakMode(const acqbench::SoakSettings& soak, const std::string& json)
{
    std::println("mne_acq_bench {} (mne_acq {}) soak, {} s per run{}", MNE_CPP_VERSION, acq_build_hash(), soak.seconds,
                 soak.gap > 0 ? std::format(", dropping {} samples on purpose", soak.gap) : std::string());
    std::fflush(stdout);
    const std::vector<acqbench::SoakResult> results = acqbench::runSoak(soak);
    JSONArray runs;
    bool passed = true;
    for (const acqbench::SoakResult& r : results) {
        std::println("  {:<10} {:>5} ch x {:>8.1f} Hz {:>7.1f} s  samples {:>10}  blocks {:>8}  lost {:>6}  reported {:>6}  "
                     "unreported {:>3}  gaps {:>2}{}  {}",
                     r.source, r.channels, r.nominalRate, r.seconds, r.samples, r.blocks, r.lost, r.reported, r.unreported(),
                     r.gaps, r.gapRun ? std::format("  injected {:>6}", r.injected) : std::string(),
                     r.violations.empty() ? "passed" : "FAILED");
        for (const std::string& violation : r.violations) {
            std::println("    {}", violation);
        }
        passed &= r.violations.empty();
        runs.append(acqbench::soakJson(r));
    }
    std::fflush(stdout);
    if (!json.empty()) {
        const JSONObject report{{"tool", "mne_acq_bench"},
                                {"mode", "soak"},
                                {"version", MNE_CPP_VERSION},
                                {"build", acq_build_hash()},
                                {"seconds", soak.seconds},
                                {"gap", soak.gap},
                                {"min_rate", soak.minRate},
                                {"threads", static_cast<int>(std::thread::hardware_concurrency())},
                                {"passed", passed},
                                {"runs", runs}};
        std::ofstream file(path_from_utf8(json), std::ios::binary | std::ios::trunc);
        file << JSONDocument(report).to_json();
        if (!file.flush()) {
            Log::critical("Cannot write {}", json);
            return 1;
        }
    }
    if (!passed) {
        Log::critical("A soak run lost samples without reporting them, delivered wrong data or missed its rate");
        return 1;
    }
    return 0;
}

bool writeJson(const std::string& path, const std::vector<Metric>& metrics, const Settings& s)
{
    JSONArray list;
    for (const Metric& m : metrics) {
        JSONObject metric{{"name", m.name},
                          {"value", m.value},
                          {"unit", m.unit},
                          {"better", m.higherIsBetter ? "higher" : "lower"},
                          {"target", m.target}};
        if (m.counts) {
            metric.insert("samples", static_cast<double>(m.counts->samples));
            metric.insert("blocks", static_cast<double>(m.counts->blocks));
            metric.insert("lost", static_cast<double>(m.counts->lost));
        }
        list.append(metric);
    }
    const JSONObject report{{"tool", "mne_acq_bench"},
                            {"version", MNE_CPP_VERSION},
                            {"build", acq_build_hash()},
                            {"quick", s.quick},
                            {"repeats", s.repeats},
                            {"paced_seconds", s.pacedSeconds},
                            {"threads", static_cast<int>(std::thread::hardware_concurrency())},
                            {"metrics", list}};
    std::ofstream file(path_from_utf8(path), std::ios::binary | std::ios::trunc);
    file << JSONDocument(report).to_json();
    return static_cast<bool>(file.flush());
}
} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser(
        "Performance suite of the MNE-CPP acquisition library: per-call cost of the stream protocol, commit-to-wake "
        "latency (spinning, blocking and output readers), verified throughput over a channel sweep, with ring knobs, "
        "a DMA card, an output stream and 1,000 channels with a recorder and a display, paced runs from 1 kHz to "
        "62.5 MHz that must not lose a sample, recording to FIFF (paced without loss, and flat out), and the "
        "decode/encode converters. Where threads can be pinned, the "
        "spinning wake-up and the 1,000-channel stream are repeated with producer and consumer pinned to two CPUs of "
        "the ring's NUMA node. Every value is the best of --repeats runs. With --soak, sources run by URI at their "
        "nominal rate instead, and every sample is checked.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"quick"}, "Short runs (about 10 s), for CI regression checks.", {}, {}});
    parser.add_option({{"repeats"}, "Runs per measurement.", "n", "3"});
    parser.add_option({{"json"}, "Also write the results as JSON.", "file", {}});
    parser.add_option({{"paced-seconds"},
                       "Duration of each paced run and of each --soak run, e.g. 600 for a 10-minute soak (default 10, or 2 "
                       "with --quick).",
                       "s",
                       {}});
    parser.add_option({{"rows"},
                       "Measure only these rows: comma-separated name prefixes, e.g. paced_,decode_int16 (default all). "
                       "The JSON report gives the samples, blocks and lost samples of single stream runs.",
                       "prefixes",
                       {}});
    parser.add_option({{"soak"},
                       "Soak test instead of the rows: runs each source (synthetic, fiff, lsl, comma-separated, or all) "
                       "by URI at its nominal rate for --paced-seconds through a lossless reader and checks that sample "
                       "indices are contiguous, every lost sample is reported, delivered + lost = committed and the data "
                       "equal the reference. Exit code 1 on any violation; --json writes the counts of every run.",
                       "sources",
                       {}});
    parser.add_option({{"soak-gap"},
                       "With --soak: drop this many samples on purpose in every run (synthetic and fiff: rounded up to "
                       "whole blocks of 64) and check that exactly they are reported, as one discontinuity.",
                       "n",
                       {}});
    parser.add_option({{"soak-min-rate"},
                       "With --soak: fail a run that commits fewer samples per second than this fraction of the nominal "
                       "rate (0 = no rate check, e.g. for short runs on a shared test runner; gap runs never check it).",
                       "fraction",
                       "0.98"});
    parser.add_option({{"fiff"}, "Raw FIFF file that the fiff:// soak replays in a loop.", "file", {}});
    parser.add_option({{"latency"},
                       "Engine latency instead of the rows: runs the graph replay -> filter -> trigger on the source "
                       "(synthetic, whose trigger output is recorded back) for --paced-seconds and reports the "
                       "amplifier-to-output latency of every trial trigger (p50, p99, p99.9) and the time of every node "
                       "and block from the cycle counter, against their budgets. Missed and spurious pulses are "
                       "counted (scripts/quality/check_latency_budget.py gates them); exit code 1 when nothing was "
                       "paired or a sample was lost. --json writes the report. Needs a build with mne_engine.",
                       "source",
                       {}});
    parser.process(argc, argv, "mne_acq_bench", MNE_CPP_VERSION);

    Settings settings;
    settings.quick = parser.is_set("quick");
    const std::optional<int> repeats = to_int(parser.value("repeats"));
    if (!repeats || *repeats < 1) {
        Log::critical("--repeats needs a positive integer, got '{}'", parser.value("repeats"));
        return 1;
    }
    settings.repeats = *repeats;
    if (parser.is_set("paced-seconds")) {
        const std::optional<double> seconds = to_double(parser.value("paced-seconds"));
        if (!seconds || *seconds <= 0.0) {
            Log::critical("--paced-seconds needs a positive number, got '{}'", parser.value("paced-seconds"));
            return 1;
        }
        settings.pacedSeconds = *seconds;
    }
    if (parser.is_set("rows")) {
        settings.rows = splitList(parser.value("rows"));
        if (settings.rows.empty()) {
            Log::critical("--rows needs at least one row name prefix");
            return 1;
        }
    }

    if (parser.is_set("latency")) {
        if (parser.is_set("rows") || parser.is_set("soak")) {
            Log::critical("--latency excludes --rows and --soak");
            return 1;
        }
#if defined(MNE_ACQ_BENCH_ENGINE)
        acqbench::LatencySettings latency;
        latency.source = parser.value("latency");
        latency.seconds = settings.pacedSeconds > 0.0 ? settings.pacedSeconds : (settings.quick ? 2.0 : 10.0);
        if (const std::string why = acqbench::latencyUnavailable(latency.source); !why.empty()) {
            Log::critical("--latency: {}", why);
            return 1;
        }
        return latencyMode(latency, parser.is_set("json") ? parser.value("json") : std::string());
#else
        Log::critical("--latency needs a build with mne_engine");
        return 1;
#endif
    }
    if (parser.is_set("soak")) {
        if (parser.is_set("rows")) {
            Log::critical("--soak and --rows exclude each other");
            return 1;
        }
        acqbench::SoakSettings soak;
        soak.seconds = settings.pacedSeconds > 0.0 ? settings.pacedSeconds : (settings.quick ? 2.0 : 10.0);
        soak.sources = splitList(parser.value("soak"));
        if (soak.sources == std::vector<std::string>{"all"}) {
            soak.sources = {"synthetic", "fiff", "lsl"};
        }
        if (soak.sources.empty()) {
            Log::critical("--soak needs at least one source: synthetic, fiff, lsl or all");
            return 1;
        }
        for (const std::string& source : soak.sources) {
            if (const std::string why = acqbench::soakUnavailable(source); !why.empty()) {
                Log::critical("--soak: {}", why);
                return 1;
            }
        }
        if (parser.is_set("soak-gap")) {
            const std::optional<int> gap = to_int(parser.value("soak-gap"));
            if (!gap || *gap < 1) {
                Log::critical("--soak-gap needs a positive integer, got '{}'", parser.value("soak-gap"));
                return 1;
            }
            soak.gap = static_cast<std::uint64_t>(*gap);
        }
        if (parser.is_set("soak-min-rate")) {
            const std::optional<double> minRate = to_double(parser.value("soak-min-rate"));
            if (!minRate || *minRate < 0.0 || *minRate > 1.0) {
                Log::critical("--soak-min-rate needs a fraction from 0 to 1, got '{}'", parser.value("soak-min-rate"));
                return 1;
            }
            soak.minRate = *minRate;
        }
        if (std::ranges::find(soak.sources, "fiff") != soak.sources.end()) {
            soak.fiffPath = parser.value("fiff");
            std::error_code error;
            if (soak.fiffPath.empty() || !std::filesystem::is_regular_file(path_from_utf8(soak.fiffPath), error)) {
                Log::critical("--soak fiff needs --fiff with a raw FIFF file, got '{}'", soak.fiffPath);
                return 1;
            }
        }
        return soakMode(soak, parser.is_set("json") ? parser.value("json") : std::string());
    }
    if (parser.is_set("soak-gap") || parser.is_set("soak-min-rate") || parser.is_set("fiff")) {
        Log::critical("--soak-gap, --soak-min-rate and --fiff need --soak");
        return 1;
    }

    std::println("mne_acq_bench {} (mne_acq {}), {} hardware threads", MNE_CPP_VERSION, acq_build_hash(),
                 std::thread::hardware_concurrency());
    std::fflush(stdout);
    const std::vector<Metric> metrics = run(settings);
    if (metrics.empty()) {
        Log::critical("--rows '{}' selects no row", parser.value("rows"));
        return 1;
    }
    bool lost = false;
    for (const Metric& m : metrics) {
        std::print("  {:<38} {:>12.4g} {:<12}", m.name, m.value, m.unit);
        if (m.target > 0.0) {
            const bool met = m.value >= 0.0 && (m.higherIsBetter ? m.value >= m.target : m.value <= m.target);
            std::print("{}{}{}", m.higherIsBetter ? " target >= " : " target <= ", m.target, met ? "  met" : "  MISSED");
        }
        std::println("");
        lost |= m.value < 0.0;
    }
    std::fflush(stdout);
    if (parser.is_set("json") && !writeJson(parser.value("json"), metrics, settings)) {
        Log::critical("Cannot write {}", parser.value("json"));
        return 1;
    }
    if (lost) {
        Log::critical("A stream run lost, corrupted or did not deliver samples");
        return 1;
    }
    return 0;
}
