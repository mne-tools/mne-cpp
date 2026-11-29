//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     acq_soak.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Soak runs of mne_acq_bench: synthetic://, fiff:// and lsl:// at their nominal rate, checked sample by sample.
 *
 * Gap runs hold the producer exactly: the checked reader stops at sample P and the producer may commit up to
 * P + K + capacity only, so the oldest retained sample is then P + K and the reader must report exactly K lost
 * samples. synthetic:// and fiff:// are held by a gating reader (the throttle) that consumes up to P + K, so the
 * producer waits for space there (K is rounded up to whole blocks); lsl:// by its outlet, which stops pushing at
 * P + K + capacity, while the ring overwrites what the stalled reader has not taken, as with a live device. The
 * checked reader then drains the ring before the producer goes on.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acq_soak.h"

#include <mne/acq/acq.h>
#if defined(MNE_ACQ_BENCH_RECORDING) // the FIFF bridge brings fiff://
#include <mne/acq/fiff/acq_fiff_replay.h>
#endif
#if defined(MNE_ACQ_BENCH_LSL)
#include <mne/acq/lsl/acq_lsl.h>
#include <mne/lsl/lsl_stream_info.h>
#include <mne/lsl/lsl_stream_outlet.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

namespace acqbench
{
namespace
{
using Clock = std::chrono::steady_clock;

constexpr std::size_t kMaxView = 4096;      // samples per view of the checked reader
constexpr auto kHeld = 100ms;               // a producer that commits nothing for this long while it may not is held
constexpr double kInjectAfterSeconds = 1.0; // data read before the gap
constexpr double kRateTolerance = 0.98;     // committed samples per second against the nominal rate
constexpr std::uint64_t kNoLimit = std::numeric_limits<std::uint64_t>::max();

double secondsSince(Clock::time_point start)
{
    return std::chrono::duration<double>(Clock::now() - start).count();
}

/** Copies the samples of @p view frame by frame (all channels of a sample, then the next sample) to @p out. */
void gather(const AcqBlockView& view, std::size_t sampleBytes, std::byte* out) noexcept
{
    const std::size_t frame = view.channelCount() * sampleBytes;
    for (std::size_t p = 0; p < view.partCount(); ++p) {
        const AcqBlockPart& part = view.part(p);
        if (part.channelStride == static_cast<std::ptrdiff_t>(sampleBytes) &&
            part.sampleStride == static_cast<std::ptrdiff_t>(frame)) {
            std::memcpy(out, part.data, part.samples * frame);
            out += part.samples * frame;
            continue;
        }
        for (std::size_t s = 0; s < part.samples; ++s) {
            for (std::size_t c = 0; c < view.channelCount(); ++c) {
                std::memcpy(out, part.at(c, s), sampleBytes);
                out += sampleBytes;
            }
        }
    }
}

/** What a source must have sent: checks delivered samples against it. */
class Oracle
{
public:
    Oracle() = default;
    virtual ~Oracle() = default;
    Oracle(const Oracle&) = delete;
    Oracle& operator=(const Oracle&) = delete;
    Oracle(Oracle&&) = delete;
    Oracle& operator=(Oracle&&) = delete;

    /**
     * Checks @p n delivered samples from stream sample @p first on.
     *
     * @param[in] first    Sample index of the first frame.
     * @param[in] n        Frames.
     * @param[in] frames   The frames, all channels of a sample next to each other.
     *
     * @return Samples whose data are wrong.
     */
    virtual std::uint64_t check(std::uint64_t first, std::size_t n, const std::byte* frames) = 0;

    /** @return Samples missing from the sequence by the payload, or nothing where the sample index is the payload. */
    [[nodiscard]] virtual std::optional<std::uint64_t> payloadLost() const
    {
        return std::nullopt;
    }
};

/** Opens @p uri and attaches a gating reader, so the source waits for it (an unpaced, lossless replay). */
AcqExpected<std::pair<AcqDevice, AcqReader>> openGated(const std::string& uri, std::size_t frameBytes)
{
    auto device = AcqDevice::open(uri);
    if (!device) {
        return device.error();
    }
    if (device->stream().info()->frameBytes() != frameBytes) {
        return AcqError(AcqErrorCode::ShapeMismatch, uri + " has other frames than the checked stream");
    }
    AcqReaderOptions gating;
    gating.gating = true;
    auto reader = device->stream().reader(AcqReader::ReadMode::Lossless, gating);
    if (!reader) {
        return reader.error();
    }
    if (const AcqError started = device->start(); !started.ok()) {
        return started;
    }
    return std::pair<AcqDevice, AcqReader>(std::move(*device), std::move(*reader));
}

/** synthetic://: every sample is a function of seed, index and channel, so an unpaced session of the seed is the reference. */
class SessionOracle final : public Oracle
{
public:
    static AcqExpected<std::unique_ptr<Oracle>> open(const std::string& uri, std::size_t sampleBytes, std::size_t frameBytes)
    {
        auto opened = openGated(uri, frameBytes);
        if (!opened) {
            return opened.error();
        }
        return std::unique_ptr<Oracle>(new SessionOracle(std::move(*opened), sampleBytes, frameBytes));
    }

    ~SessionOracle() override
    {
        m_device.close();
    }

    SessionOracle(const SessionOracle&) = delete;
    SessionOracle& operator=(const SessionOracle&) = delete;
    SessionOracle(SessionOracle&&) = delete;
    SessionOracle& operator=(SessionOracle&&) = delete;

    std::uint64_t check(std::uint64_t first, std::size_t n, const std::byte* frames) override
    {
        while (m_position < first) { // samples the checked reader lost
            auto view = m_reader.acquire(1, 10s, static_cast<std::size_t>(std::min<std::uint64_t>(first - m_position, kMaxView)));
            if (!view) {
                return n;
            }
            m_position = view->firstSample() + view->sampleCount();
            static_cast<void>(m_reader.release(*view));
        }
        if (m_position != first) {
            return n;
        }
        std::uint64_t wrong = 0;
        std::size_t done = 0;
        while (done < n) {
            auto view = m_reader.acquire(1, 10s, n - done);
            if (!view) {
                return wrong + (n - done);
            }
            gather(*view, m_sampleBytes, m_frames.data());
            for (std::size_t i = 0; i < view->sampleCount(); ++i) {
                wrong += std::memcmp(m_frames.data() + i * m_frameBytes, frames + (done + i) * m_frameBytes, m_frameBytes) != 0 ? 1U : 0U;
            }
            done += view->sampleCount();
            m_position += view->sampleCount();
            static_cast<void>(m_reader.release(*view));
        }
        return wrong;
    }

private:
    SessionOracle(std::pair<AcqDevice, AcqReader> opened, std::size_t sampleBytes, std::size_t frameBytes)
    : m_device(std::move(opened.first))
    , m_reader(std::move(opened.second))
    , m_sampleBytes(sampleBytes)
    , m_frameBytes(frameBytes)
    , m_frames(kMaxView * frameBytes)
    {
    }

    AcqDevice m_device;
    AcqReader m_reader;
    std::size_t m_sampleBytes;
    std::size_t m_frameBytes;
    std::vector<std::byte> m_frames;
    std::uint64_t m_position = 0;
};

/** fiff://: one unpaced pass over the file is the reference; the looped stream repeats it. */
class FileOracle final : public Oracle
{
public:
    static AcqExpected<std::unique_ptr<Oracle>> open(const std::string& uri, std::size_t sampleBytes, std::size_t frameBytes)
    {
        auto opened = openGated(uri, frameBytes);
        if (!opened) {
            return opened.error();
        }
        std::unique_ptr<FileOracle> oracle(new FileOracle(frameBytes));
        while (true) {
            auto view = opened->second.acquire(1, 30s, kMaxView);
            if (!view) {
                if (view.error().code() == AcqErrorCode::EndOfStream) {
                    break;
                }
                return AcqError(view.error().code(), "reading " + uri + ": " + view.error().text());
            }
            const std::size_t at = oracle->m_frames.size();
            oracle->m_frames.resize(at + view->sampleCount() * frameBytes);
            gather(*view, sampleBytes, oracle->m_frames.data() + at);
            static_cast<void>(opened->second.release(*view));
        }
        opened->first.close();
        oracle->m_length = oracle->m_frames.size() / frameBytes;
        if (oracle->m_length == 0) {
            return AcqError(AcqErrorCode::UnsupportedFormat, uri + " has no samples");
        }
        return std::unique_ptr<Oracle>(std::move(oracle));
    }

    std::uint64_t check(std::uint64_t first, std::size_t n, const std::byte* frames) override
    {
        std::uint64_t wrong = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const std::uint64_t at = (first + i) % m_length;
            wrong += std::memcmp(m_frames.data() + at * m_frameBytes, frames + i * m_frameBytes, m_frameBytes) != 0 ? 1U : 0U;
        }
        return wrong;
    }

private:
    explicit FileOracle(std::size_t frameBytes)
    : m_frameBytes(frameBytes)
    {
    }

    std::size_t m_frameBytes;
    std::vector<std::byte> m_frames;
    std::uint64_t m_length = 0;
};

/**
 * lsl://: channel c of the sample with payload index i carries i * channels + c (float64, exact), so the payload
 * tells which samples are missing, whatever the sample index says.
 */
class PayloadOracle final : public Oracle
{
public:
    explicit PayloadOracle(std::size_t channels)
    : m_channels(channels)
    {
    }

    std::uint64_t check(std::uint64_t /*first*/, std::size_t n, const std::byte* frames) override
    {
        std::uint64_t wrong = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const std::byte* frame = frames + i * m_channels * sizeof(double);
            double head = 0.0;
            std::memcpy(&head, frame, sizeof(double));
            const double index = std::floor(head / static_cast<double>(m_channels));
            bool consistent = index >= 0.0 && index * static_cast<double>(m_channels) == head;
            for (std::size_t c = 1; consistent && c < m_channels; ++c) {
                double value = 0.0;
                std::memcpy(&value, frame + c * sizeof(double), sizeof(double));
                consistent = value == index * static_cast<double>(m_channels) + static_cast<double>(c);
            }
            const auto payload = static_cast<std::uint64_t>(index);
            if (!consistent || payload < m_next) { // corrupted, repeated or out of order
                ++wrong;
                continue;
            }
            m_lost += payload - m_next;
            m_next = payload + 1;
        }
        return wrong;
    }

    /** Counts the samples after the last delivered one as missing, up to @p pushed. */
    void finish(std::uint64_t pushed)
    {
        if (pushed > m_next) {
            m_lost += pushed - m_next;
            m_next = pushed;
        }
    }

    [[nodiscard]] std::optional<std::uint64_t> payloadLost() const override
    {
        return m_lost;
    }

private:
    std::size_t m_channels;
    std::uint64_t m_next = 0;
    std::uint64_t m_lost = 0;
};

/** Holds the producer of a gap run: it may commit samples up to a given index only. */
class ProducerHold
{
public:
    ProducerHold() = default;
    virtual ~ProducerHold() = default;
    ProducerHold(const ProducerHold&) = delete;
    ProducerHold& operator=(const ProducerHold&) = delete;
    ProducerHold(ProducerHold&&) = delete;
    ProducerHold& operator=(ProducerHold&&) = delete;

    /**
     * Lets the producer commit up to (not including) sample @p end.
     *
     * @param[in] end   First sample the producer may not commit.
     *
     * @return false if the producer is already past what it may hold back.
     */
    virtual bool holdAt(std::uint64_t end) = 0;

    /** Lets the producer go on. */
    virtual void release() = 0;
};

/**
 * A gating reader that consumes everything up to a limit: with the limit at end - capacity, the producer of a
 * live source waits for space once it has committed up to end (to the last whole block before it).
 */
class Throttle final : public ProducerHold
{
public:
    Throttle(AcqReader reader, std::uint64_t capacity)
    : m_reader(std::move(reader))
    , m_capacity(capacity)
    , m_thread([this] { run(); })
    {
    }

    ~Throttle() override
    {
        m_limit.store(kNoLimit, std::memory_order_release);
        m_stop.store(true, std::memory_order_release);
        m_thread.join();
    }

    Throttle(const Throttle&) = delete;
    Throttle& operator=(const Throttle&) = delete;
    Throttle(Throttle&&) = delete;
    Throttle& operator=(Throttle&&) = delete;

    bool holdAt(std::uint64_t end) override
    {
        if (end < m_capacity || m_position.load(std::memory_order_acquire) > end - m_capacity) {
            return false;
        }
        m_limit.store(end - m_capacity, std::memory_order_release);
        return true;
    }

    void release() override
    {
        m_limit.store(kNoLimit, std::memory_order_release);
    }

private:
    void run()
    {
        while (!m_stop.load(std::memory_order_acquire)) {
            const std::uint64_t limit = m_limit.load(std::memory_order_acquire);
            const std::uint64_t position = m_position.load(std::memory_order_relaxed);
            if (position >= limit) {
                std::this_thread::sleep_for(1ms);
                continue;
            }
            auto view = m_reader.acquire(1, 20ms, static_cast<std::size_t>(std::min<std::uint64_t>(limit - position, kMaxView)));
            if (!view) {
                if (view.error().code() != AcqErrorCode::Timeout) {
                    std::this_thread::sleep_for(1ms);
                }
                continue;
            }
            const std::uint64_t end = view->firstSample() + view->sampleCount();
            static_cast<void>(m_reader.release(*view));
            m_position.store(end, std::memory_order_release);
        }
    }

    AcqReader m_reader;
    std::uint64_t m_capacity;
    std::atomic<std::uint64_t> m_limit{kNoLimit};
    std::atomic<std::uint64_t> m_position{0};
    std::atomic<bool> m_stop{false};
    std::thread m_thread; // last: starts once the members it uses exist
};

#if defined(MNE_ACQ_BENCH_LSL)
/**
 * An in-tree LSL outlet that pushes the payload index at a fixed rate, from when an inlet streams from it. As a
 * hold it stops pushing at a payload index: lsl:// commits every sample that arrives, so it then commits up to
 * exactly that sample, while the ring overwrites what a stalled reader has not taken, as with a live device.
 */
class LslFeed final : public ProducerHold
{
public:
    LslFeed(const std::string& name, std::size_t channels, double rate)
    : m_outlet(stream_info(name, "EEG", static_cast<int>(channels), rate, ChannelFormat::Double64, name))
    , m_channels(channels)
    , m_rate(rate)
    {
    }

    ~LslFeed() override
    {
        stop();
    }

    LslFeed(const LslFeed&) = delete;
    LslFeed& operator=(const LslFeed&) = delete;
    LslFeed(LslFeed&&) = delete;
    LslFeed& operator=(LslFeed&&) = delete;

    void start()
    {
        m_thread = std::thread([this] { run(); });
    }

    /** Stops pushing; pushed() and seconds() are final afterwards. */
    void stop()
    {
        m_stop.store(true, std::memory_order_release);
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }

    bool holdAt(std::uint64_t end) override
    {
        m_hold.store(end, std::memory_order_release);
        return pushed() <= end;
    }

    void release() override
    {
        m_hold.store(kNoLimit, std::memory_order_release);
    }

    /** @return Samples pushed so far. */
    [[nodiscard]] std::uint64_t pushed() const noexcept
    {
        return m_pushed.load(std::memory_order_acquire);
    }

    /** @return Whether an inlet streamed from the outlet in time. */
    [[nodiscard]] bool connected() const noexcept
    {
        return m_connected.load(std::memory_order_acquire);
    }

    /** @return Seconds from the first push to stop(); valid after stop(). */
    [[nodiscard]] double seconds() const noexcept
    {
        return m_seconds;
    }

private:
    void run()
    {
        const auto patience = Clock::now() + 10s;
        while (!m_outlet.have_consumers()) {
            if (m_stop.load(std::memory_order_acquire) || Clock::now() > patience) {
                return;
            }
            std::this_thread::sleep_for(1ms);
        }
        m_connected.store(true, std::memory_order_release);
        const std::size_t chunk = std::max<std::size_t>(1, static_cast<std::size_t>(m_rate / 500.0)); // 2 ms
        std::vector<std::vector<double>> samples;
        samples.reserve(chunk);
        const Clock::time_point start = Clock::now();
        std::uint64_t next = 0;
        while (!m_stop.load(std::memory_order_acquire)) {
            const std::uint64_t hold = m_hold.load(std::memory_order_acquire);
            if (next >= hold) {
                std::this_thread::sleep_for(1ms);
                continue;
            }
            // Paced from the start: after a hold, the samples that fell due meanwhile follow at once
            const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(chunk, hold - next));
            const std::chrono::duration<double> due(static_cast<double>(next + n) / m_rate);
            std::this_thread::sleep_until(start + std::chrono::duration_cast<Clock::duration>(due));
            samples.resize(n, std::vector<double>(m_channels));
            for (std::size_t s = 0; s < n; ++s) {
                for (std::size_t c = 0; c < m_channels; ++c) {
                    samples[s][c] = static_cast<double>((next + s) * m_channels + c);
                }
            }
            m_outlet.push_chunk_double(samples);
            next += n;
            m_pushed.store(next, std::memory_order_release);
        }
        m_seconds = secondsSince(start);
    }

    stream_outlet m_outlet;
    std::size_t m_channels;
    double m_rate;
    std::thread m_thread;
    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_connected{false};
    std::atomic<std::uint64_t> m_pushed{0};
    std::atomic<std::uint64_t> m_hold{kNoLimit};
    double m_seconds = 0.0;
};
#endif

/** How one source is opened and checked. */
struct SourcePlan
{
    std::string uri;          /**< The source under test, paced in real time. */
    std::string referenceUri; /**< synthetic and fiff: the unpaced reference. */
    double rate = 0.0;        /**< Nominal samples per second and channel. */
    std::size_t block = 1;    /**< Most samples the producer commits at once. */
    std::size_t holdStep = 1; /**< The producer can be held at multiples of this; gaps are rounded up to it. */
};

std::string uniqueName()
{
    std::random_device random;
    return std::format("mne_acq_bench_soak_{:08x}{:08x}", random(), random());
}

/** What a source does around the checked run: feed it (lsl://) and hold it (gap runs). */
struct SourceHooks
{
    /** After the start; false: the source cannot run. */
    std::function<bool()> afterStart = [] {
        return true;
    };
    /** Before the stop; returns the samples that must arrive first (0: none). */
    std::function<std::uint64_t()> beforeStop = [] {
        return std::uint64_t(0);
    };
    /** Gap runs: the hold; nullptr = a throttle on the stream. */
    ProducerHold* hold = nullptr;
};

/** Reads, checks and counts one soak or gap run. */
class SoakRun
{
public:
    SoakRun(SoakResult& result, const SourcePlan& plan, const SoakSettings& settings)
    : m_result(result)
    , m_plan(plan)
    , m_settings(settings)
    {
    }

    /** Opens the source, runs it for the settings' duration and fills the result. */
    void run(const SourceHooks& hooks, const std::function<std::unique_ptr<Oracle>(const AcqStreamInfo&)>& makeOracle)
    {
        m_result.uri = m_plan.uri;
        m_result.nominalRate = m_plan.rate;
        auto device = AcqDevice::open(m_plan.uri);
        if (!device) {
            violate("cannot open " + m_plan.uri + ": " + device.error().text());
            return;
        }
        const AcqStream stream = device->stream();
        const std::shared_ptr<const AcqStreamInfo> info = stream.info();
        m_result.channels = info->channelCount();
        m_sampleBytes = bytesPerSample(info->format);
        m_frames.resize(kMaxView * info->frameBytes());
        m_capacity = stream.stats().capacitySamples;
        auto reader = stream.reader(AcqReader::ReadMode::Lossless);
        if (!reader) {
            violate("cannot attach the reader: " + reader.error().text());
            return;
        }
        m_reader = std::move(*reader);
        std::optional<Throttle> throttle;
        m_hold = hooks.hold;
        if (m_result.gapRun && m_hold == nullptr) {
            AcqReaderOptions gating;
            gating.gating = true;
            auto gate = stream.reader(AcqReader::ReadMode::Lossless, gating);
            if (!gate) {
                violate("cannot attach the throttle: " + gate.error().text());
                return;
            }
            m_hold = &throttle.emplace(std::move(*gate), m_capacity);
        }
        m_oracle = makeOracle(*info);
        if (!m_oracle) {
            return; // makeOracle named the violation
        }

        if (const AcqError started = device->start(); !started.ok()) {
            violate("cannot start: " + started.text());
            return;
        }
        const Clock::time_point start = Clock::now();
        const bool fed = hooks.afterStart();
        bool injected = false;
        double until = m_settings.seconds;
        while (fed && m_result.violations.empty()) {
            // A gap run lasts until its gap is behind it, however short the duration
            const double elapsed = secondsSince(start);
            if (elapsed >= until && (!m_result.gapRun || injected)) {
                break;
            }
            if (elapsed >= until + 30.0) {
                violate(std::format("no gap after {:.1f} s: {} samples read", elapsed, m_next));
                break;
            }
            if (!readOnce(200ms)) {
                break;
            }
            if (m_result.gapRun && !injected && m_next >= static_cast<std::uint64_t>(kInjectAfterSeconds * m_plan.rate)) {
                injected = true;
                inject(stream);
                until = std::max(until, secondsSince(start) + 1.0);
            }
        }
        if (m_hold != nullptr) {
            m_hold->release();
        }
        const std::uint64_t pushed = hooks.beforeStop();
        const double seconds = secondsSince(start);
        // lsl://: what was pushed must arrive before the source stops
        const auto patience = Clock::now() + 10s;
        while (pushed > 0 && stream.stats().committed < pushed && Clock::now() < patience && readOnce(10ms)) {
        }
        const AcqError stopped = device->stop();
        if (!stopped.ok()) {
            violate("stop: " + stopped.text());
        }
        while (readOnce(0ns)) { // drain what was committed before the stop
        }
        if (auto* payload = dynamic_cast<PayloadOracle*>(m_oracle.get())) {
            payload->finish(pushed);
        }
        throttle.reset();
        m_hold = nullptr;
        const AcqReaderStats stats = m_reader.stats();
        m_result.committed = stream.stats().committed;
        m_result.reported = stats.lost;
        m_result.overruns = stats.overruns;
        m_result.seconds = m_result.seconds > 0.0 ? m_result.seconds : seconds;
        m_result.rate = static_cast<double>(m_result.committed) / m_result.seconds;
        m_result.lost = m_oracle->payloadLost().value_or(m_result.skippedByIndex);
        if (const AcqError last = device->lastError(); !last.ok()) {
            violate("the source failed: " + last.text());
        }
        device->close();
        verify(stats);
    }

    /** Sets the duration of the run, where it is not the reader's (the LSL feed's pushing time). */
    void setSeconds(double seconds) noexcept
    {
        m_result.seconds = seconds;
    }

private:
    void violate(std::string text)
    {
        m_result.violations.push_back(std::move(text));
    }

    /** Takes one view, checks and counts it. @return false at the end of the data or on an error. */
    bool readOnce(std::chrono::nanoseconds timeout)
    {
        auto view = m_reader.acquire(1, timeout, kMaxView);
        if (!view) {
            if (view.error().code() == AcqErrorCode::Timeout) {
                return timeout > 0ns;
            }
            if (view.error().code() != AcqErrorCode::EndOfStream || timeout > 0ns) {
                violate("acquire: " + view.error().text());
            }
            return false;
        }
        const std::uint64_t first = view->firstSample();
        const std::size_t n = view->sampleCount();
        if (first < m_next) {
            violate(std::format("sample index went back from {} to {}", m_next, first));
        } else if (first > m_next) {
            ++m_result.gaps;
            m_result.skippedByIndex += first - m_next;
        }
        gather(*view, m_sampleBytes, m_frames.data());
        static_cast<void>(m_reader.release(*view)); // an overrun counts in the reader's stats
        m_result.mismatched += m_oracle->check(first, n, m_frames.data());
        m_result.samples += n;
        ++m_result.blocks;
        m_next = first + n;
        if (m_releaseAt != 0 && m_next >= m_releaseAt) {
            m_releaseAt = 0;
            m_hold->release();
        }
        return true;
    }

    /**
     * Stalls the checked reader at its position P while the producer may commit up to P + K + capacity only;
     * the reader then must report the K samples before the oldest retained one as lost.
     */
    void inject(const AcqStream& stream)
    {
        const std::uint64_t p = m_next;
        const std::uint64_t k = (m_settings.gap + m_plan.holdStep - 1) / m_plan.holdStep * m_plan.holdStep;
        const std::uint64_t end = p + k + m_capacity;
        if (!m_hold->holdAt(end)) {
            violate(std::format("cannot drop {} samples at sample {}: the producer is already past {}", k, p, end));
            return;
        }
        const auto patience = std::chrono::duration<double>(static_cast<double>(m_capacity + k) / m_plan.rate) + 10s;
        const Clock::time_point start = Clock::now();
        std::uint64_t committed = stream.stats().committed;
        Clock::time_point changed = start;
        while (true) {
            std::this_thread::sleep_for(1ms);
            const std::uint64_t now = stream.stats().committed;
            if (now != committed) {
                committed = now;
                changed = Clock::now();
            } else if (Clock::now() - changed >= kHeld && committed <= end && end - committed < m_plan.holdStep) {
                break; // the producer may not commit its next block
            }
            if (Clock::now() - start > patience) {
                violate(std::format("the producer did not stop at sample {} (committed {})", end, committed));
                return;
            }
        }
        if (committed != end) {
            violate(std::format("the producer stopped at sample {}, not {}", committed, end));
            return;
        }
        m_result.injected = k;
        m_releaseAt = end; // held until the reader has drained the ring, which may not be overwritten meanwhile
    }

    void verify(const AcqReaderStats& stats)
    {
        SoakResult& r = m_result;
        if (r.unreported() != 0) {
            violate(std::format("{} samples missing from the sequence, {} reported lost", r.lost, r.reported));
        }
        if (r.skippedByIndex != r.reported) {
            violate(std::format("the sample index skipped {} samples, {} reported lost", r.skippedByIndex, r.reported));
        }
        if (stats.delivered != r.samples) {
            violate(std::format("the reader counted {} delivered samples, the views held {}", stats.delivered, r.samples));
        }
        if (r.samples + r.reported != r.committed) {
            violate(std::format("{} delivered + {} lost != {} committed", r.samples, r.reported, r.committed));
        }
        if (r.mismatched != 0) {
            violate(std::format("{} samples differ from the reference", r.mismatched));
        }
        if (r.overruns != 0) {
            violate(std::format("{} views were overwritten while held", r.overruns));
        }
        if (r.gapRun) {
            if (r.injected == 0 || r.reported != r.injected || r.lost != r.injected || r.gaps != 1) {
                violate(std::format("dropped {} samples on purpose; reported {} lost in {} discontinuities, {} missing", r.injected,
                                    r.reported, r.gaps, r.lost));
            }
        } else if (r.reported != 0 || r.gaps != 0) {
            violate(std::format("lost {} samples in {} discontinuities at the nominal rate", r.reported, r.gaps));
        }
        // The producer is paced from the start; a few blocks of start-up and stop are allowed for.
        const double expected = kRateTolerance * r.nominalRate * r.seconds - 2.0 * static_cast<double>(m_plan.block);
        if (static_cast<double>(r.committed) < expected) {
            violate(std::format("committed {} samples in {:.2f} s, below {:.0f} % of the nominal {} Hz", r.committed,
                                r.seconds, 100.0 * kRateTolerance, r.nominalRate));
        }
    }

    SoakResult& m_result;
    const SourcePlan& m_plan;
    const SoakSettings& m_settings;
    AcqReader m_reader;
    std::unique_ptr<Oracle> m_oracle;
    std::vector<std::byte> m_frames;
    std::size_t m_sampleBytes = 0;
    std::uint64_t m_capacity = 0;
    std::uint64_t m_next = 0; // the sample index the next view should start at
    ProducerHold* m_hold = nullptr;
    std::uint64_t m_releaseAt = 0;
};

/** @return The oracle of @p source for @p info, or nothing after recording why in @p result. */
std::unique_ptr<Oracle> oracleOf(const std::string& source, const SourcePlan& plan, const AcqStreamInfo& info, SoakResult& result)
{
    if (source == "lsl") {
        if (info.format != AcqSampleFormat::Float64) {
            result.violations.emplace_back("the LSL stream is not float64");
            return nullptr;
        }
        return std::make_unique<PayloadOracle>(info.channelCount());
    }
    const std::size_t sampleBytes = bytesPerSample(info.format);
    auto oracle = source == "synthetic" ? SessionOracle::open(plan.referenceUri, sampleBytes, info.frameBytes())
                                        : FileOracle::open(plan.referenceUri, sampleBytes, info.frameBytes());
    if (!oracle) {
        result.violations.push_back("cannot open the reference " + plan.referenceUri + ": " + oracle.error().text());
        return nullptr;
    }
    return std::move(*oracle);
}

std::string fiffUri(const std::string& path, const std::string& query)
{
    return "fiff://" + path + "?" + query;
}

SoakResult runSource(const std::string& source, const SoakSettings& settings)
{
    SoakResult result;
    result.source = source;
    result.gapRun = settings.gap > 0;
    result.requestedGap = settings.gap;
    const bool gap = result.gapRun;
    SourcePlan plan;
    const auto oracle = [&](const AcqStreamInfo& info) {
        return oracleOf(source, plan, info, result);
    };

    // Gap runs need the producer to overrun a whole ring while the reader stalls: rings hold max(65536 samples,
    // 2 s), so they run at about 20-33 kS/s, where the stall lasts 2-3.5 s. The throttle holds synthetic:// and
    // fiff:// at whole blocks of 64.
    if (source == "synthetic") {
        const std::string params = gap ? "eeg=4&stim=0&sfreq=32768&block=64&seed=7" : "eeg=64&sfreq=1000&seed=7";
        plan.uri = "synthetic://?" + params;
        plan.referenceUri = plan.uri + "&realtime=0";
        plan.rate = gap ? 32768.0 : 1000.0;
        plan.block = gap ? 64 : 10;
        plan.holdStep = plan.block;
        SoakRun(result, plan, settings).run({}, oracle);
    } else if (source == "fiff") {
        plan.uri = fiffUri(settings.fiffPath, gap ? "loop=1&speed=64&block=64" : "loop=1");
        plan.referenceUri = fiffUri(settings.fiffPath, "realtime=0&block=1000");
        auto probe = AcqDevice::open(plan.referenceUri);
        if (!probe) {
            result.uri = plan.uri;
            result.violations.push_back("cannot open " + plan.referenceUri + ": " + probe.error().text());
            return result;
        }
        const double sfreq = probe->stream().info()->sfreq;
        probe->close();
        plan.rate = gap ? 64.0 * sfreq : sfreq;
        plan.block = gap ? 64 : static_cast<std::size_t>(std::max(1.0, std::round(sfreq / 100.0)));
        plan.holdStep = plan.block;
        SoakRun(result, plan, settings).run({}, oracle);
    } else {
#if defined(MNE_ACQ_BENCH_LSL)
        const std::size_t channels = gap ? 4 : 8;
        plan.rate = gap ? 32768.0 : 1000.0;
        plan.block = static_cast<std::size_t>(std::max(1.0, std::round(plan.rate / 100.0))); // the lsl:// pull size
        const std::string name = uniqueName();
        plan.uri = "lsl://" + name + "?timeout=10";
        LslFeed feed(name, channels, plan.rate);
        SoakRun run(result, plan, settings);
        SourceHooks hooks;
        hooks.afterStart = [&feed, &result] {
            feed.start();
            const auto patience = Clock::now() + 10s;
            while (!feed.connected() && Clock::now() < patience) {
                std::this_thread::sleep_for(1ms);
            }
            if (!feed.connected()) {
                result.violations.emplace_back("lsl:// did not stream from the outlet within 10 s");
            }
            return feed.connected();
        };
        hooks.beforeStop = [&feed, &run] {
            feed.stop();
            run.setSeconds(feed.seconds());
            return feed.pushed();
        };
        hooks.hold = &feed;
        run.run(hooks, oracle);
#endif
    }
    return result;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string soakUnavailable(std::string_view source)
{
    if (source == "synthetic") {
        return {};
    }
    if (source == "fiff") {
#if defined(MNE_ACQ_BENCH_RECORDING)
        return {};
#else
        return "fiff:// is not part of this build (no mne_acq_fiff)";
#endif
    }
    if (source == "lsl") {
#if defined(MNE_ACQ_BENCH_LSL)
        return {};
#else
        return "lsl:// is not part of this build (no mne_acq_lsl)";
#endif
    }
    return "unknown source '" + std::string(source) + "'; known: synthetic, fiff, lsl";
}

//=============================================================================================================

std::vector<SoakResult> runSoak(const SoakSettings& settings)
{
#if defined(MNE_ACQ_BENCH_RECORDING)
    static_cast<void>(registerFiffScheme()); // a static link would drop the backends' initialisers
#endif
#if defined(MNE_ACQ_BENCH_LSL)
    static_cast<void>(registerLslScheme());
#endif
    std::vector<SoakResult> results;
    results.reserve(settings.sources.size());
    for (const std::string& source : settings.sources) {
        results.push_back(runSource(source, settings));
    }
    return results;
}

//=============================================================================================================

JsonObject soakJson(const SoakResult& result)
{
    JsonArray violations;
    for (const std::string& violation : result.violations) {
        violations.append(violation);
    }
    return JsonObject{{"source", result.source},
                      {"uri", result.uri},
                      {"gap_run", result.gapRun},
                      {"channels", result.channels},
                      {"nominal_rate", result.nominalRate},
                      {"rate", result.rate},
                      {"seconds", result.seconds},
                      {"committed", result.committed},
                      {"samples", result.samples},
                      {"blocks", result.blocks},
                      {"lost", result.lost},
                      {"reported", result.reported},
                      {"unreported", result.unreported()},
                      {"gaps", result.gaps},
                      {"index_skipped", result.skippedByIndex},
                      {"requested_gap", result.requestedGap},
                      {"injected", result.injected},
                      {"mismatched", result.mismatched},
                      {"overruns", result.overruns},
                      {"passed", result.violations.empty()},
                      {"violations", violations}};
}

} // namespace acqbench
