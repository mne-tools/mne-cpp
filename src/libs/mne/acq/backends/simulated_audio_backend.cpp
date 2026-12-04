//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     simulated_audio_backend.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    simulated-audio:// : a clocked audio output device simulated in software, optionally into a file.
 *
 * The device has one output stream, "audio", of float32 channels at a fixed rate, and records what it plays in the
 * input stream "audio_capture" (OutputCapture, as synthetic://?trigger_out=1 does for its trigger line). Its clock
 * thread plays one period of frames at every period boundary of the device clock, as the callback of a sound card
 * does: what the application has committed in time, zeros for the rest (an underrun; the stream's UnderrunFill is
 * Zero, as for every output that reaches a person, and the writer learns the gap from
 * SampleBlockWriter::underrun()). With a target path, every played frame, zeros included, is also appended to that
 * file as interleaved little-endian float32. OutputCapture::setClock() maps every sample of both streams to the
 * host time it is played at; their timebase is a clock domain of its own.
 *
 * The thread records how late it wakes for each period in a histogram (1 us bins up to 100 ms), reported as
 * status controls: the output jitter of the device clock, p50, p99, p99.9 and the maximum, with the number of
 * periods and of frames played as underrun. A hardware device plays on its own crystal; there the same
 * numbers describe how late the callback runs, which is the margin the writer has.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/detail/device_uri_params.h>
#include <mne/acq/device_backend.h>
#include <mne/acq/device_registry.h>
#include <mne/acq/devices/device_schemes.h>
#include <mne/acq/output_capture.h>
#include <mne/acq/sample_convert.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

using Clock = std::chrono::steady_clock;

std::int64_t now_ns() noexcept
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
}

/** What a simulated-audio:// URI asks for. */
struct AudioConfig
{
    std::size_t channels = 2;
    double sfreq = 48000.0;
    std::size_t period = 64;   /**< Frames per period of the device clock. */
    std::size_t buffer = 4096; /**< Frames the output ring holds. */
    std::string file;          /**< Where played frames go; empty: nowhere. */
    ThreadPolicy thread;       /**< Placement and priority of the clock thread. */
};

StreamExpected<AudioConfig> parse_config(const DeviceURI& uri)
{
    AudioConfig config;
    const auto channels = detail::paramInt(uri, "channels", 2, 1, 64);
    const auto sfreq = detail::paramDouble(uri, "sfreq", 48000.0, 1.0, 1e6);
    const auto period = detail::paramInt(uri, "period", 64, 1, 1 << 16);
    const auto buffer = detail::paramInt(uri, "buffer", 4096, 2, 1 << 22);
    auto thread = detail::paramThreadPolicy(uri);
    for (const StreamError& error : {channels.error(), sfreq.error(), period.error(), buffer.error(), thread.error()}) {
        if (!error.ok()) {
            return error;
        }
    }
    config.channels = static_cast<std::size_t>(*channels);
    config.sfreq = *sfreq;
    config.period = static_cast<std::size_t>(*period);
    config.buffer = std::max(static_cast<std::size_t>(*buffer), 2 * config.period);
    config.file = uri.target;
    config.thread = std::move(*thread);
    return config;
}

/** Status controls, in the order of SimulatedAudioBackend::controls(). */
enum AudioStatus : std::size_t
{
    kPeriods = 0,
    kUnderrunFrames,
    kJitterP50,
    kJitterP99,
    kJitterP999,
    kJitterMax,
    kStatusCount
};

/**
 * A clocked audio output simulated by a thread: plays one period per period of the clock, zeros where the
 * application has not committed frames.
 */
class SimulatedAudioBackend final : public DeviceBackend
{
public:
    static StreamExpected<std::unique_ptr<DeviceBackend>> open(const DeviceURI& uri)
    {
        auto config = parse_config(uri);
        if (!config) {
            return config.error();
        }
        std::unique_ptr<SimulatedAudioBackend> backend(new SimulatedAudioBackend(std::move(*config), uri.toString()));
        StreamInfo info;
        info.name = "audio";
        info.sourceId = backend->m_uri;
        info.direction = StreamDirection::Output;
        info.format = SampleFormat::Float32;
        info.layout = SampleLayout::Interleaved;
        info.sfreq = backend->m_config.sfreq;
        info.underrunFill = UnderrunFill::Zero;
        info.channels.resize(backend->m_config.channels);
        for (std::size_t c = 0; c < info.channels.size(); ++c) {
            info.channels[c].name = "audio " + std::to_string(c + 1);
            info.channels[c].kind = StreamChannelKind::Audio;
            info.channels[c].rangeMin = -1.0;
            info.channels[c].rangeMax = 1.0;
        }
        SampleStreamOptions options;
        options.capacitySamples = backend->m_config.buffer;
        options.mirror = false;
        auto output = backend->addCapturedOutputStream(std::move(info), options);
        if (!output) {
            return output.error();
        }
        backend->m_output = *output;
        if (!backend->m_config.file.empty()) {
            // The file gets what the capture recorded, read back period by period on the clock thread
            auto played = backend->m_output->capture().reader(StreamReader::ReadMode::Lossless);
            if (!played) {
                return played.error();
            }
            backend->m_played.emplace(std::move(*played));
        }
        backend->publishTimebase();
        return std::unique_ptr<DeviceBackend>(std::move(backend));
    }

    ~SimulatedAudioBackend() override
    {
        stop();
        if (m_file != nullptr) {
            std::fclose(m_file);
        }
    }

    SimulatedAudioBackend(const SimulatedAudioBackend&) = delete;
    SimulatedAudioBackend& operator=(const SimulatedAudioBackend&) = delete;

    DeviceDescription description() const override
    {
        return {"simulated-audio", "", std::to_string(m_config.channels) + " channel audio output at " + std::to_string(std::llround(m_config.sfreq)) + " Hz, periods of " + std::to_string(m_config.period) + " frames" + (m_config.file.empty() ? "" : ", played into " + m_config.file),
                m_uri};
    }

    StreamError start() override
    {
        if (!m_config.file.empty() && m_file == nullptr) {
            m_file = std::fopen(m_config.file.c_str(), "wb");
            if (m_file == nullptr) {
                return {StreamErrorCode::DeviceIo, "cannot write the played audio to " + m_config.file};
            }
        }
        m_stop.store(false, std::memory_order_relaxed);
        m_startNs = now_ns();
        m_startSample = m_output->position();
        ClockModel clock;
        clock.sfreq = m_config.sfreq;
        clock.anchorSample = m_startSample;
        clock.anchorHostNs = m_startNs;
        clock.uncertaintyNs = 0.0;
        clock.source = ClockSource::Host;
        m_output->setClock(clock);
        auto thread = start_thread(m_config.thread, [this] { run(); });
        if (!thread) {
            return thread.error();
        }
        m_thread = std::move(*thread);
        return {};
    }

    void stop() override
    {
        m_stop.store(true, std::memory_order_release);
        if (m_thread.joinable()) {
            m_thread.join();
        }
        if (m_file != nullptr) {
            std::fflush(m_file);
        }
    }

    std::vector<DeviceControlInfo> controls() const override
    {
        const auto status = [](const char* id, const char* label, const char* description, ControlValueType type, const char* unit) {
            DeviceControlInfo info;
            info.id = id;
            info.label = label;
            info.group = "Output";
            info.description = description;
            info.kind = DeviceControlKind::Status;
            info.type = type;
            info.unit = unit;
            return info;
        };
        std::vector<DeviceControlInfo> list;
        list.reserve(kStatusCount);
        list.push_back(status("output/periods", "Periods", "Periods the device clock has played.", ControlValueType::Int, ""));
        list.push_back(status("output/underrun_frames", "Underrun frames", "Frames played as zeros because none were committed.", ControlValueType::Int, ""));
        list.push_back(status("output/jitter_p50", "Jitter p50", "Median lateness of the device clock's wake-up per period.", ControlValueType::Double, "us"));
        list.push_back(status("output/jitter_p99", "Jitter p99", "99th percentile of the lateness per period.", ControlValueType::Double, "us"));
        list.push_back(status("output/jitter_p999", "Jitter p99.9", "99.9th percentile of the lateness per period.", ControlValueType::Double, "us"));
        list.push_back(status("output/jitter_max", "Jitter max", "Largest lateness of a period.", ControlValueType::Double, "us"));
        return list;
    }

    StreamExpected<ControlValue> readControl(std::size_t index) override
    {
        switch (index) {
            case kPeriods:
                return ControlValue(static_cast<std::int64_t>(m_periods.load(std::memory_order_acquire)));
            case kUnderrunFrames:
                return ControlValue(static_cast<std::int64_t>(m_output->stats().fill));
            case kJitterP50:
                return ControlValue(percentile_us(0.5));
            case kJitterP99:
                return ControlValue(percentile_us(0.99));
            case kJitterP999:
                return ControlValue(percentile_us(0.999));
            case kJitterMax:
                return ControlValue(static_cast<double>(m_maxLatenessNs.load(std::memory_order_acquire)) * 1e-3);
            default:
                return StreamError(StreamErrorCode::InvalidParameter, "no control " + std::to_string(index));
        }
    }

private:
    static constexpr std::size_t kBins = 100000; /**< Lateness histogram: 1 us bins up to 100 ms, the last one open. */

    SimulatedAudioBackend(AudioConfig config, std::string uri)
    : m_config(std::move(config))
    , m_uri(std::move(uri))
    , m_frames(m_config.period * m_config.channels, 0.0F)
    , m_histogram(std::make_unique<std::atomic<std::uint64_t>[]>(kBins))
    {
    }

    /** The stream's clock domain: its own, at the sampling rate where that is a whole number of Hz. */
    void publishTimebase()
    {
        const double whole = std::round(m_config.sfreq);
        if (whole != m_config.sfreq) {
            return;
        }
        static std::atomic<std::uint64_t> devices{0};
        StreamTimebase timebase;
        timebase.domain = clock_domain_id("simulated-audio:" + std::to_string(devices.fetch_add(1)) + ":" + m_uri);
        timebase.ticksPerSecond = static_cast<std::uint64_t>(whole);
        timebase.ticksPerSample = 1;
        timebase.sampleAlignment = 1;
        timebase.lock = ClockLockState::PhaseLocked;
        m_output->setTimebase(timebase);
    }

    /** The lateness below which a share @p q of the periods woke, in us. */
    double percentile_us(double q) const
    {
        const std::uint64_t total = m_periods.load(std::memory_order_acquire);
        if (total == 0) {
            return 0.0;
        }
        const auto wanted = static_cast<std::uint64_t>(std::ceil(q * static_cast<double>(total)));
        std::uint64_t seen = 0;
        for (std::size_t bin = 0; bin < kBins; ++bin) {
            seen += m_histogram[bin].load(std::memory_order_relaxed);
            if (seen >= wanted) {
                return static_cast<double>(bin) + 0.5;
            }
        }
        return static_cast<double>(kBins);
    }

    /** The device clock: one period at every period boundary, until stop(). */
    void run()
    {
        const std::size_t period = m_config.period;
        const std::size_t channels = m_config.channels;
        const double nsPerFrame = 1e9 / m_config.sfreq;
        while (!m_stop.load(std::memory_order_acquire)) {
            const std::uint64_t first = m_output->position();
            const std::int64_t due = m_startNs + std::llround(static_cast<double>(first - m_startSample) * nsPerFrame);
            std::this_thread::sleep_until(Clock::time_point(std::chrono::nanoseconds(due)));
            const std::int64_t lateness = std::max<std::int64_t>(now_ns() - due, 0);
            m_histogram[std::min<std::size_t>(static_cast<std::size_t>(lateness / 1000), kBins - 1)].fetch_add(1, std::memory_order_relaxed);
            if (lateness > m_maxLatenessNs.load(std::memory_order_relaxed)) {
                m_maxLatenessNs.store(lateness, std::memory_order_relaxed);
            }

            // What the application committed in time, the stream's fill for the rest, recorded back
            if (!m_output->play(period).ok()) {
                reportError(StreamError(StreamErrorCode::Internal, "the simulated audio output could not play a period"));
                return;
            }
            if (m_played) {
                write_played(period, channels);
            }
            m_periods.fetch_add(1, std::memory_order_release);
        }
    }

    /** Appends the period the capture recorded to the file. */
    void write_played(std::size_t period, std::size_t channels)
    {
        for (std::size_t done = 0; done < period;) {
            auto view = m_played->acquire(0, std::chrono::nanoseconds(0), period - done);
            if (!view || view->sampleCount() == 0) {
                return;
            }
            const std::size_t got = view->sampleCount();
            static_cast<void>(decode(*view, StridedMatrixRef<float>::columnMajor(m_frames.data(), channels, got)));
            static_cast<void>(m_played->release(*view));
            static_cast<void>(std::fwrite(m_frames.data(), sizeof(float), got * channels, m_file));
            done += got;
        }
    }

    AudioConfig m_config;
    std::string m_uri;
    OutputCapture* m_output = nullptr;    /**< "audio", played on the clock thread, and "audio_capture". */
    std::optional<StreamReader> m_played; /**< Reads "audio_capture" back for the file. */
    std::vector<float> m_frames;          /**< One period, interleaved; allocated at open. */
    std::unique_ptr<std::atomic<std::uint64_t>[]> m_histogram;
    std::FILE* m_file = nullptr;
    std::thread m_thread;
    std::atomic<bool> m_stop{false};
    std::int64_t m_startNs = 0;      /**< Host time of the first period after start(). */
    std::uint64_t m_startSample = 0; /**< Sample played first after start(). */
    std::atomic<std::uint64_t> m_periods{0};
    std::atomic<std::int64_t> m_maxLatenessNs{0};
};

DeviceSchemeInfo scheme_info()
{
    DeviceSchemeInfo info;
    info.scheme = "simulated-audio";
    info.description = "A clocked audio output simulated in software: one output stream \"audio\" played period by period on the device clock, "
                       "zeros on underrun, optionally into a file (the target) as interleaved float32; reports its output jitter.";
    info.exampleUri = "simulated-audio://?channels=2&sfreq=48000&period=64";
    info.parameters = {
        {"channels", "int", "2", "Output channels."},
        {"sfreq", "double", "48000", "Sampling rate in Hz."},
        {"period", "int", "64", "Frames the device clock plays per period, like the buffer size of a sound card."},
        {"buffer", "int", "4096", "Frames the output ring holds (at least two periods): how far ahead the application may write."},
        {"cpus", "string", "", "Comma-separated CPUs for the clock thread."},
        {"priority", "string", "normal", "Clock thread priority: normal, high or realtime."},
    };
    return info;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

StreamError mne::register_simulated_audio_scheme()
{
    static const StreamError result = DeviceRegistry::instance().registerScheme(scheme_info(), &SimulatedAudioBackend::open, [](std::chrono::milliseconds) {
        return std::vector<DiscoveredDevice>{
            {"simulated-audio://", "Simulated audio output", "simulated-audio", "2 channels, 48 kHz, periods of 64 frames", true}};
    });
    return result;
}
