//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     blochsim_backend.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    blochsim:// : an MR scanner simulated by the Bloch equations, with a reactive FLASH sequence and sequence feedback.
 *
 * The physics of ex_mri_closed_loop as a device. One thread runs the sequence and the scanner TR by TR: at a fixed
 * point before each TR it emits one sample of each feedback output stream - "pmc" (the head pose for prospective
 * motion correction) and "rf" (a requested flip angle, an MR transmit channel and so an output to a person) - and
 * applies what the client committed in time; a sample the client did not commit in time is played as zeros
 * (invalid), the sequence keeps its state and reports the TR as late. It never waits for the client in real time;
 * the lockstep pacing, for deterministic simulations, waits a bounded time for the feedback of every TR once the
 * client has written to the stream. Then the sequence resolves its signal graph (only the parameters downstream of a
 * changed input are recomputed), the Bloch simulator plays the hardware block on the brain phantom, and the readout
 * goes out as complex samples with an MRReadoutHeader segment. Input streams: "kspace" (geometry KSpace), "tracker"
 * (the head pose an optical tracker measures at the end of every TR, the pose of the next TR) and "sequence" (what
 * the sequence played per TR). The feedback streams are recorded back ("pmc_capture", "rf_capture").
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bloch_simulator.h"
#include "flash_sequence.h"

#include <mne/acq/devices/device_schemes.h>
#include <mne/acq/device_backend.h>
#include <mne/acq/device_registry.h>
#include <mne/acq/mr_readout.h>
#include <mne/acq/output_capture.h>
#include <mne/acq/stream_reader.h>
#include <mne/acq/thread_policy.h>
#include <mne/acq/detail/device_uri_params.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <complex>
#include <condition_variable>
#include <cstring>
#include <format>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::detail;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

using Clock = std::chrono::steady_clock;

/** How the TRs are paced. */
enum class Pacing : std::uint8_t
{
    Realtime, /**< One TR per TR of wall time; feedback that is late is late. */
    Lockstep, /**< As fast as possible, waiting a bounded time for the feedback of every TR (deterministic simulation). */
    Free      /**< As fast as possible, never waiting. */
};

/** A step of the motion script: from TR @c tr on the head is in @c pose. */
struct MotionStep
{
    std::uint64_t tr = 0;
    MRPose pose;
};

struct Config
{
    FLASHProtocol protocol;
    double noise = 0.1;
    std::uint64_t seed = 0;
    std::vector<MotionStep> motion;
    std::uint64_t frames = 0;
    Pacing pacing = Pacing::Realtime;
    double feedbackLead = 1e-3;
    double lockstepTimeout = 1.0;
    double trackerNoise = 0.0;
    ThreadPolicy thread;
};

StreamError invalid(std::string what)
{
    return {StreamErrorCode::InvalidParameter, std::move(what)};
}

/** Parses "tr:yaw[:pitch[:roll[:x[:y[:z]]]]]" steps separated by ';' (degrees and millimetres). */
StreamExpected<std::vector<MotionStep>> parse_motion(std::string_view text)
{
    std::vector<MotionStep> steps;
    while (!text.empty()) {
        const std::size_t end = text.find(';');
        std::string_view step = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        if (step.empty()) {
            continue;
        }
        std::array<double, 7> values{};
        std::size_t count = 0;
        while (!step.empty()) {
            const std::size_t colon = step.find(':');
            const std::string_view field = step.substr(0, colon);
            step = colon == std::string_view::npos ? std::string_view() : step.substr(colon + 1);
            double value = 0.0;
            const auto [ptr, ec] = std::from_chars(field.data(), field.data() + field.size(), value);
            if (ec != std::errc() || ptr != field.data() + field.size() || count == values.size()) {
                return invalid("motion: a step is tr:yaw[:pitch[:roll[:x[:y[:z]]]]] in degrees and mm, steps separated by ';'");
            }
            values[count++] = value;
        }
        if (count < 2 || values[0] < 0.0 || values[0] != std::floor(values[0])) {
            return invalid("motion: a step starts with a TR (a whole number from 0) and a yaw in degrees");
        }
        MotionStep motion;
        motion.tr = static_cast<std::uint64_t>(values[0]);
        motion.pose = pose_from_angles(degrees(values[1]), degrees(values[2]), degrees(values[3]));
        motion.pose.translation = {values[4] * 1e-3, values[5] * 1e-3, values[6] * 1e-3};
        steps.push_back(motion);
    }
    std::ranges::sort(steps, {}, &MotionStep::tr);
    return steps;
}

StreamExpected<Config> parse_config(const DeviceURI& uri)
{
    if (!uri.target.empty()) {
        return invalid("target '" + uri.target + "': blochsim:// takes no target, only parameters");
    }
    const auto matrix = paramInt(uri, "matrix", 32, 8, 256);
    const auto fov = paramDouble(uri, "fov", 220.0, 10.0, 1000.0);
    const auto slice = paramDouble(uri, "slice", 5.0, 0.5, 50.0);
    const auto tr = paramDouble(uri, "tr", 10.0, 1.0, 10000.0);
    const auto te = paramDouble(uri, "te", 0.0, 0.0, 1000.0);
    const auto flip = paramDouble(uri, "flip", 15.0, 0.1, 180.0);
    const auto maxFlip = paramDouble(uri, "max_flip", 90.0, 0.1, 180.0);
    const auto dwell = paramInt(uri, "dwell", 1, 1, 16);
    const auto raster = paramDouble(uri, "raster", 10.0, 1.0, 100.0);
    const auto gmax = paramDouble(uri, "gmax", 40.0, 1.0, 1000.0);
    const auto smax = paramDouble(uri, "smax", 150.0, 1.0, 10000.0);
    const auto b1 = paramDouble(uri, "b1", 15.0, 0.1, 1000.0);
    const auto noise = paramDouble(uri, "noise", 0.1, 0.0, 1e6);
    const auto seed = paramInt(uri, "seed", 0, 0, INT64_MAX);
    const auto frames = paramInt(uri, "frames", 0, 0, INT64_MAX);
    const auto lead = paramDouble(uri, "feedback_lead", 1.0, 0.0, 10000.0);
    const auto timeout = paramDouble(uri, "lockstep_timeout", 1000.0, 1.0, 3.6e6);
    const auto trackerNoise = paramDouble(uri, "tracker_noise", 0.0, 0.0, 100.0);
    auto thread = paramThreadPolicy(uri);
    for (const StreamError& error : {matrix.error(), fov.error(), slice.error(), tr.error(), te.error(), flip.error(), maxFlip.error(), dwell.error(),
                                     raster.error(), gmax.error(), smax.error(), b1.error(), noise.error(), seed.error(), frames.error(), lead.error(),
                                     timeout.error(), trackerNoise.error(), thread.error()}) {
        if (!error.ok()) {
            return error;
        }
    }
    if (*matrix % 2 != 0) {
        return invalid("matrix=" + std::to_string(*matrix) + " must be even: k = 0 lies at sample matrix/2");
    }
    Config c;
    const std::string_view sequence = uri.param("sequence").value_or("flash");
    if (sequence != "flash") {
        return invalid("sequence=" + std::string(sequence) + ": blochsim:// plays flash (a spoiled gradient echo); epi is planned");
    }
    const std::string_view pacing = uri.param("pacing").value_or("realtime");
    if (pacing == "realtime") {
        c.pacing = Pacing::Realtime;
    } else if (pacing == "lockstep") {
        c.pacing = Pacing::Lockstep;
    } else if (pacing == "free") {
        c.pacing = Pacing::Free;
    } else {
        return invalid("pacing=" + std::string(pacing) + ": realtime, lockstep or free");
    }
    auto motion = parse_motion(uri.param("motion").value_or(""));
    if (!motion) {
        return motion.error();
    }
    c.motion = std::move(*motion);
    c.protocol = flash_protocol();
    c.protocol.matrix = static_cast<std::int32_t>(*matrix);
    c.protocol.dwell = static_cast<std::int32_t>(*dwell);
    c.protocol.fov = millimetres(*fov);
    c.protocol.slice_thickness = millimetres(*slice);
    c.protocol.repetition_time = milliseconds(*tr);
    c.protocol.echo_time = milliseconds(*te);
    c.protocol.flip = degrees(*flip);
    c.protocol.max_flip = degrees(*maxFlip);
    c.protocol.limits = {MRGradient(*gmax * 1e-3), MRSlewRate(*smax), microseconds(*raster)};
    c.protocol.max_b1 = MRField(*b1 * 1e-6);
    c.noise = *noise;
    c.seed = static_cast<std::uint64_t>(*seed);
    c.frames = static_cast<std::uint64_t>(*frames);
    c.feedbackLead = *lead * 1e-3;
    c.lockstepTimeout = *timeout * 1e-3;
    c.trackerNoise = *trackerNoise;
    c.thread = std::move(*thread);
    return c;
}

/** @return Whether the protocol's sequence fits into its TR; the reason otherwise. */
StreamError check_feasible(const FLASHProtocol& protocol)
{
    FLASHSequence probe(protocol);
    HardwareBlock block;
    const DispatchTelemetry telemetry = probe.dispatch(0, block);
    if (!telemetry.feasible) {
        return invalid(std::format("the FLASH sequence does not fit: it needs a TR of at least {:.2f} ms within the gradient limits", telemetry.minimum_tr_us * 1e-3));
    }
    return {};
}

StreamChannelInfo channel(std::string name, StreamChannelKind kind, StreamUnit unit)
{
    StreamChannelInfo info;
    info.name = std::move(name);
    info.kind = kind;
    info.unit = unit;
    return info;
}

std::string source_id(const Config& c)
{
    return "blochsim:seed=" + std::to_string(c.seed);
}

StreamInfo kspace_info(const Config& c)
{
    const FLASHProtocol& p = c.protocol;
    const double pixel = value_in(p.fov, millimetres(1.0)) / p.matrix;
    StreamInfo info;
    info.name = "kspace";
    info.sourceId = source_id(c);
    info.format = SampleFormat::ComplexFloat32;
    info.sfreq = p.matrix / p.repetition_time.si();
    info.channels.push_back(channel("RX 001", StreamChannelKind::MrReceive, StreamUnit::None));
    info.segmentation.mode = StreamSegmentation::Mode::Triggered;
    info.segmentation.samplesPerSegment = static_cast<std::uint32_t>(p.matrix);
    info.segmentation.headerBytes = sizeof(MRReadoutHeader);
    info.segmentation.headerSchema = mr_readout_schema;
    info.geometry.kind = StreamGeometryKind::KSpace;
    info.geometry.shape = {static_cast<std::uint32_t>(p.matrix), static_cast<std::uint32_t>(p.matrix), 1};
    info.geometry.voxelSize = {pixel, pixel, value_in(p.slice_thickness, millimetres(1.0))};
    const double origin = -0.5 * p.matrix * pixel;
    info.geometry.affine = {pixel, 0.0, 0.0, origin, 0.0, pixel, 0.0, origin, 0.0, 0.0, info.geometry.voxelSize[2], 0.0, 0.0, 0.0, 0.0, 1.0};
    info.geometry.frame = "scanner";
    info.geometry.trajectory = "cartesian";
    info.properties = {{"sequence", "flash"},
                       {"tr_ms", std::format("{}", value_in(p.repetition_time, milliseconds(1.0)))},
                       {"flip_deg", std::format("{}", value_in(p.flip, degrees(1.0)))},
                       {"dwell_us", std::format("{}", value_in(p.limits.raster, microseconds(1.0)) * p.dwell)}};
    return info;
}

StreamInfo tracker_info(const Config& c)
{
    StreamInfo info;
    info.name = "tracker";
    info.sourceId = source_id(c);
    info.format = SampleFormat::Float64;
    info.sfreq = 1.0 / c.protocol.repetition_time.si();
    for (const char* name : {"q1", "q2", "q3"}) {
        info.channels.push_back(channel(name, StreamChannelKind::Orientation, StreamUnit::None));
    }
    for (const char* name : {"x", "y", "z"}) {
        info.channels.push_back(channel(name, StreamChannelKind::Position, StreamUnit::Meter));
    }
    return info;
}

/** Channels of the "sequence" stream: what the sequence played in each TR. */
enum SequenceChannel : std::uint8_t
{
    SeqFlip,
    SeqEchoTime,
    SeqRFDuration,
    SeqPeakGradient,
    SeqPeakSlew,
    SeqYaw,
    SeqRecomputed,
    SeqLate,
    SeqChannels
};

StreamInfo sequence_info(const Config& c)
{
    StreamInfo info;
    info.name = "sequence";
    info.sourceId = source_id(c);
    info.format = SampleFormat::Float64;
    info.sfreq = 1.0 / c.protocol.repetition_time.si();
    info.channels.push_back(channel("flip_deg", StreamChannelKind::Misc, StreamUnit::None));
    info.channels.push_back(channel("te", StreamChannelKind::Misc, StreamUnit::Second));
    info.channels.push_back(channel("rf_duration", StreamChannelKind::Misc, StreamUnit::Second));
    info.channels.push_back(channel("peak_gradient", StreamChannelKind::Misc, StreamUnit::TeslaPerMeter));
    info.channels.push_back(channel("peak_slew", StreamChannelKind::Misc, StreamUnit::None));
    info.channels.push_back(channel("yaw_deg", StreamChannelKind::Misc, StreamUnit::None));
    info.channels.push_back(channel("recomputed", StreamChannelKind::Misc, StreamUnit::None));
    info.channels.push_back(channel("feedback_late", StreamChannelKind::Misc, StreamUnit::None));
    return info;
}

StreamInfo pmc_info(const Config& c)
{
    StreamInfo info = tracker_info(c);
    info.name = "pmc";
    info.direction = StreamDirection::Output;
    info.channels.insert(info.channels.begin(), channel("valid", StreamChannelKind::Misc, StreamUnit::None));
    return info;
}

StreamInfo rf_info(const Config& c)
{
    StreamInfo info;
    info.name = "rf";
    info.sourceId = source_id(c);
    info.direction = StreamDirection::Output;
    info.format = SampleFormat::Float64;
    info.sfreq = 1.0 / c.protocol.repetition_time.si();
    info.channels.push_back(channel("valid", StreamChannelKind::Misc, StreamUnit::None));
    StreamChannelInfo flip = channel("flip_deg", StreamChannelKind::MrTransmit, StreamUnit::None);
    flip.rangeMin = 0.0;
    flip.rangeMax = 180.0;
    info.channels.push_back(std::move(flip));
    info.underrunFill = UnderrunFill::Zero;
    return info;
}

/** One feedback output stream: the stream, its recording and the device's reader of the recording. */
struct FeedbackStream
{
    OutputCapture* capture = nullptr;
    std::optional<StreamReader> played;
    std::array<double, 7> values{};
    std::uint64_t late = 0;
};

class BlochSimBackend final : public DeviceBackend
{
public:
    static StreamExpected<std::unique_ptr<DeviceBackend>> open(const DeviceURI& uri)
    {
        auto config = parse_config(uri);
        if (!config) {
            return config.error();
        }
        if (StreamError error = check_feasible(config->protocol); !error.ok()) {
            return error;
        }
        std::unique_ptr<BlochSimBackend> backend(new BlochSimBackend(std::move(*config), uri.toString()));
        if (StreamError error = backend->create_streams(); !error.ok()) {
            return error;
        }
        return std::unique_ptr<DeviceBackend>(std::move(backend));
    }

    ~BlochSimBackend() override
    {
        stop();
    }

    BlochSimBackend(const BlochSimBackend&) = delete;
    BlochSimBackend& operator=(const BlochSimBackend&) = delete;

    DeviceDescription description() const override
    {
        const FLASHProtocol& p = m_config.protocol;
        return {"blochsim", "",
                std::format("Bloch-simulated scanner: FLASH, matrix {}, FOV {:.0f} mm, TR {:.1f} ms, {} isochromats", p.matrix, value_in(p.fov, millimetres(1.0)),
                            value_in(p.repetition_time, milliseconds(1.0)), m_simulator.isochromat_count()),
                m_uri};
    }

    StreamError start() override
    {
        m_stop.store(false, std::memory_order_relaxed);
        const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
        ClockModel clock;
        clock.anchorHostNs = now;
        clock.utcOffsetNs = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count() - now;
        clock.source = ClockSource::Nominal;
        const double rate = 1.0 / m_config.protocol.repetition_time.si();
        clock.sfreq = rate * m_config.protocol.matrix;
        clock.anchorSample = m_tr * static_cast<std::uint64_t>(m_config.protocol.matrix);
        m_kspace->setClock(clock);
        clock.sfreq = rate;
        clock.anchorSample = m_tr;
        m_tracker->setClock(clock);
        m_sequenceStream->setClock(clock);
        m_pmc.capture->setClock(clock);
        m_rf.capture->setClock(clock);
        m_running.store(true, std::memory_order_release);
        auto thread = start_thread(m_config.thread, [this] { run(); });
        if (!thread) {
            m_running.store(false, std::memory_order_release);
            return thread.error();
        }
        m_thread = std::move(*thread);
        return {};
    }

    void stop() override
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stop.store(true, std::memory_order_release);
        }
        m_wake.notify_all();
        if (m_thread.joinable()) {
            m_thread.join();
        }
        m_running.store(false, std::memory_order_release);
    }

    std::vector<DeviceControlInfo> controls() const override
    {
        const auto parameter = [](std::string id, std::string label, std::string description, ControlValueType type, std::string unit, double minimum,
                                  double maximum, std::uint8_t when) {
            DeviceControlInfo info;
            info.id = std::move(id);
            info.label = std::move(label);
            info.group = "Sequence";
            info.description = std::move(description);
            info.type = type;
            info.writable = true;
            info.when = when;
            info.unit = std::move(unit);
            info.minimum = minimum;
            info.maximum = maximum;
            return info;
        };
        const auto status = [](std::string id, std::string label, std::string description, ControlValueType type, std::string unit) {
            DeviceControlInfo info;
            info.id = std::move(id);
            info.label = std::move(label);
            info.group = "Status";
            info.description = std::move(description);
            info.kind = DeviceControlKind::Status;
            info.type = type;
            info.unit = std::move(unit);
            return info;
        };
        std::vector<DeviceControlInfo> list;
        list.reserve(kControlCount);
        list.push_back(parameter("flip", "Flip angle", "Flip angle without a request on the rf stream, from the next TR on.", ControlValueType::Double, "deg",
                                 0.1, 180.0, ControlWhenAlways));
        list.push_back(parameter("max_flip", "Flip angle limit", "Largest flip angle a request on the rf stream may set (transmit limit).",
                                 ControlValueType::Double, "deg", 0.1, 180.0, ControlWhenAlways));
        DeviceControlInfo tr = parameter("tr", "TR", "Repetition time; changes the rates of every stream.", ControlValueType::Double, "ms", 1.0, 10000.0,
                                         ControlWhenOpened | ControlWhenStopped);
        tr.changesStreamInfo = true;
        list.push_back(std::move(tr));
        list.push_back(parameter("te", "TE", "Echo time from the next TR on; 0 or less than the shortest plays the shortest.", ControlValueType::Double, "ms",
                                 0.0, 1000.0, ControlWhenAlways));
        list.push_back(parameter("readout_dwell", "Readout dwell", "Time per readout sample from the next TR on, a multiple of the gradient raster.",
                                 ControlValueType::Double, "us", 1.0, 1600.0, ControlWhenAlways));
        list.push_back(parameter("pmc", "Prospective motion correction", "Whether the sequence follows the head pose of the pmc stream.",
                                 ControlValueType::Bool, "", 0.0, 1.0, ControlWhenAlways));
        list.push_back(parameter("scanning", "Scanning", "Plays TRs; off pauses the sequence at the next TR boundary.", ControlValueType::Bool, "", 0.0, 1.0,
                                 ControlWhenAlways));
        list.push_back(status("tr_index", "TR", "TRs played so far.", ControlValueType::Int, ""));
        list.push_back(status("late_feedback", "Late feedback", "Feedback samples of the pmc and rf streams that missed their TR.", ControlValueType::Int, ""));
        list.push_back(status("echo_time", "Echo time", "The echo time played in the last TR.", ControlValueType::Double, "ms"));
        return list;
    }

    StreamExpected<ControlValue> readControl(std::size_t index) override
    {
        switch (index) {
            case kFlip:
                return ControlValue(m_flipDeg.load(std::memory_order_relaxed));
            case kMaxFlip:
                return ControlValue(m_maxFlipDeg.load(std::memory_order_relaxed));
            case kTR:
                return ControlValue(value_in(m_config.protocol.repetition_time, milliseconds(1.0)));
            case kTE:
                return ControlValue(m_teMs.load(std::memory_order_relaxed));
            case kDwell:
                return ControlValue(m_dwellUs.load(std::memory_order_relaxed));
            case kPMC:
                return ControlValue(m_pmcEnabled.load(std::memory_order_relaxed));
            case kScanning:
                return ControlValue(m_scanning.load(std::memory_order_relaxed));
            case kTRIndex:
                return ControlValue(static_cast<std::int64_t>(m_played.load(std::memory_order_relaxed)));
            case kLateFeedback:
                return ControlValue(static_cast<std::int64_t>(m_lateTotal.load(std::memory_order_relaxed)));
            case kEchoTime:
                return ControlValue(m_echoTimeMs.load(std::memory_order_relaxed));
            default:
                return StreamErrorCode::NotSupported;
        }
    }

    StreamError writeControl(std::size_t index, const ControlValue& value) override
    {
        switch (index) {
            case kFlip:
                m_flipDeg.store(std::get<double>(value), std::memory_order_relaxed);
                break;
            case kMaxFlip:
                m_maxFlipDeg.store(std::get<double>(value), std::memory_order_relaxed);
                break;
            case kTR:
                return set_repetition_time(std::get<double>(value));
            case kTE:
                m_teMs.store(std::get<double>(value), std::memory_order_relaxed);
                break;
            case kDwell: {
                const double raster = value_in(m_config.protocol.limits.raster, microseconds(1.0));
                const double ticks = std::round(std::get<double>(value) / raster);
                if (ticks < 1.0 || ticks > 16.0) {
                    return invalid(std::format("a readout dwell of {} us is not 1 to 16 gradient rasters of {} us", std::get<double>(value), raster));
                }
                m_dwellUs.store(ticks * raster, std::memory_order_relaxed);
                break;
            }
            case kPMC:
                m_pmcEnabled.store(std::get<bool>(value), std::memory_order_relaxed);
                break;
            case kScanning:
                m_scanning.store(std::get<bool>(value), std::memory_order_relaxed);
                m_wake.notify_all();
                break;
            default:
                return StreamErrorCode::NotSupported;
        }
        m_controlsChanged.store(true, std::memory_order_release);
        if (!m_running.load(std::memory_order_acquire)) {
            apply_controls(m_tr);
        }
        return {};
    }

private:
    static constexpr std::size_t kFlip = 0;
    static constexpr std::size_t kMaxFlip = 1;
    static constexpr std::size_t kTR = 2;
    static constexpr std::size_t kTE = 3;
    static constexpr std::size_t kDwell = 4;
    static constexpr std::size_t kPMC = 5;
    static constexpr std::size_t kScanning = 6;
    static constexpr std::size_t kTRIndex = 7;
    static constexpr std::size_t kLateFeedback = 8;
    static constexpr std::size_t kEchoTime = 9;
    static constexpr std::size_t kControlCount = 10;

    BlochSimBackend(Config config, std::string uri)
    : m_config(std::move(config))
    , m_uri(std::move(uri))
    , m_phantom(m_config.protocol.matrix * 2 / 3)
    , m_simulator(m_phantom, m_config.protocol, m_config.noise, m_config.seed)
    , m_sequence(m_config.protocol)
    , m_trackerNoise(m_config.seed + 1)
    , m_samples(static_cast<std::size_t>(m_config.protocol.matrix))
    , m_flipDeg(value_in(m_config.protocol.flip, degrees(1.0)))
    , m_maxFlipDeg(value_in(m_config.protocol.max_flip, degrees(1.0)))
    , m_teMs(value_in(m_config.protocol.echo_time, milliseconds(1.0)))
    , m_dwellUs(value_in(m_config.protocol.limits.raster, microseconds(1.0)) * m_config.protocol.dwell)
    {
    }

    StreamError create_streams()
    {
        SampleStreamOptions small;
        small.capacitySamples = 4096;
        auto kspace = addInputStream(kspace_info(m_config));
        auto tracker = addInputStream(tracker_info(m_config), small);
        auto sequence = addInputStream(sequence_info(m_config), small);
        if (!kspace || !tracker || !sequence) {
            return !kspace ? kspace.error() : (!tracker ? tracker.error() : sequence.error());
        }
        m_kspace = *kspace;
        m_tracker = *tracker;
        m_sequenceStream = *sequence;
        SampleStreamOptions feedback;
        feedback.capacitySamples = 256;
        for (const auto& [stream, info] : {std::pair{&m_pmc, pmc_info(m_config)}, std::pair{&m_rf, rf_info(m_config)}}) {
            auto capture = addCapturedOutputStream(info, feedback);
            if (!capture) {
                return capture.error();
            }
            stream->capture = *capture;
            auto played = stream->capture->capture().reader(StreamReader::ReadMode::Lossless);
            if (!played) {
                return played.error();
            }
            stream->played.emplace(std::move(*played));
        }
        publish_timebases();
        return {};
    }

    /** All streams on one clock domain when the k-space rate is a whole number of Hz: one tick per k-space sample. */
    void publish_timebases()
    {
        const double rate = m_config.protocol.matrix / m_config.protocol.repetition_time.si();
        if (std::abs(rate - std::round(rate)) > 1e-9 * rate || rate < 1.0) {
            return;
        }
        static std::atomic<std::uint64_t> devices{0};
        StreamTimebase timebase;
        timebase.domain = clock_domain_id("blochsim:" + std::to_string(devices.fetch_add(1)) + ":" + m_uri);
        timebase.ticksPerSecond = static_cast<std::uint64_t>(std::llround(rate));
        timebase.lock = ClockLockState::PhaseLocked;
        timebase.ticksPerSample = 1;
        m_kspace->stream().setTimebase(timebase);
        timebase.ticksPerSample = static_cast<std::uint64_t>(m_config.protocol.matrix);
        m_tracker->stream().setTimebase(timebase);
        m_sequenceStream->stream().setTimebase(timebase);
        m_pmc.capture->setTimebase(timebase);
        m_rf.capture->setTimebase(timebase);
    }

    /** The TR, only while the device does not run: every stream gets the new rate from TR @c m_tr on. */
    StreamError set_repetition_time(double ms)
    {
        FLASHProtocol protocol = m_sequence.protocol();
        protocol.repetition_time = milliseconds(ms);
        if (StreamError error = check_feasible(protocol); !error.ok()) {
            return error;
        }
        m_config.protocol.repetition_time = protocol.repetition_time;
        const auto matrix = static_cast<std::uint64_t>(protocol.matrix);
        for (StreamWriter* writer : {m_kspace, m_tracker, m_sequenceStream}) {
            StreamInfo info = *writer->stream().info();
            info.sfreq = writer == m_kspace ? protocol.matrix / protocol.repetition_time.si() : 1.0 / protocol.repetition_time.si();
            if (writer == m_kspace) {
                info.properties = kspace_info(m_config).properties;
            }
            if (StreamError error = writer->updateInfo(std::move(info), writer == m_kspace ? m_tr * matrix : m_tr); !error.ok()) {
                return error;
            }
        }
        m_sequence.set_protocol(protocol);
        DeviceControlEvent event;
        event.kind = DeviceControlEventKind::ValueChanged;
        event.control = kTR;
        event.value = ms;
        event.sample = m_tr * matrix;
        publishControlEvent(event);
        return {};
    }

    /** Takes the control values into the protocol from TR @p tr on and reports the changes. */
    void apply_controls(std::uint64_t tr) noexcept
    {
        if (!m_controlsChanged.exchange(false, std::memory_order_acq_rel)) {
            return;
        }
        FLASHProtocol protocol = m_sequence.protocol();
        protocol.flip = degrees(m_flipDeg.load(std::memory_order_relaxed));
        protocol.max_flip = degrees(m_maxFlipDeg.load(std::memory_order_relaxed));
        protocol.echo_time = milliseconds(m_teMs.load(std::memory_order_relaxed));
        protocol.dwell = static_cast<std::int32_t>(std::lround(m_dwellUs.load(std::memory_order_relaxed) / value_in(protocol.limits.raster, microseconds(1.0))));
        const FLASHProtocol previous = m_sequence.protocol();
        if (!m_sequence.set_protocol(protocol)) {
            return;
        }
        const std::uint64_t sample = tr * static_cast<std::uint64_t>(protocol.matrix);
        const auto report = [this, sample](std::size_t control, double value) noexcept {
            DeviceControlEvent event;
            event.kind = DeviceControlEventKind::ValueChanged;
            event.control = static_cast<std::uint32_t>(control);
            event.value = value;
            event.sample = sample;
            publishControlEvent(event);
        };
        if (!(previous.flip == protocol.flip)) {
            report(kFlip, value_in(protocol.flip, degrees(1.0)));
        }
        if (!(previous.max_flip == protocol.max_flip)) {
            report(kMaxFlip, value_in(protocol.max_flip, degrees(1.0)));
        }
        if (!(previous.echo_time == protocol.echo_time)) {
            report(kTE, value_in(protocol.echo_time, milliseconds(1.0)));
        }
        if (previous.dwell != protocol.dwell) {
            report(kDwell, value_in(protocol.limits.raster, microseconds(1.0)) * protocol.dwell);
        }
    }

    /** Sleeps until @p deadline or stop(); false on stop(). */
    bool sleep_until(Clock::time_point deadline)
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_wake.wait_until(lock, deadline, [this] { return m_stop.load(std::memory_order_acquire); });
        return !m_stop.load(std::memory_order_acquire);
    }

    /** Lockstep: waits until the client has committed the sample of TR @p tr, if it writes the stream at all. */
    void wait_for_feedback(const FeedbackStream& stream, std::uint64_t tr)
    {
        const SampleStream output = stream.capture->output();
        if (output.stats().committed == 0) {
            return;
        }
        const Clock::time_point deadline = Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(m_config.lockstepTimeout));
        while (output.stats().committed <= tr && Clock::now() < deadline && !m_stop.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::microseconds(20));
        }
    }

    /** Emits the feedback sample of TR @p tr of @p stream and reads back what was emitted; false if it was not written in time. */
    bool play_feedback(FeedbackStream& stream, std::size_t channels)
    {
        if (!stream.capture->play(1).ok()) {
            return false;
        }
        auto view = stream.played->acquire(1, std::chrono::nanoseconds(0), 1);
        if (!view) {
            return false;
        }
        const SampleBlockReadPart& part = view->part(0);
        for (std::size_t c = 0; c < channels && c < stream.values.size(); ++c) {
            std::memcpy(&stream.values[c], part.at(c, 0), sizeof(double));
        }
        static_cast<void>(stream.played->release(*view));
        return stream.values[0] > 0.5;
    }

    /** Reports feedback of @p name that missed TR @p tr. */
    void report_late(const char* name, std::uint64_t tr)
    {
        m_lateTotal.fetch_add(1, std::memory_order_relaxed);
        DeviceControlEvent event;
        event.kind = DeviceControlEventKind::Alert;
        event.severity = ControlSeverity::Warning;
        event.control = kLateFeedback;
        event.value = static_cast<std::int64_t>(m_lateTotal.load(std::memory_order_relaxed));
        event.sample = tr * static_cast<std::uint64_t>(m_config.protocol.matrix);
        std::array<char, 96> text{};
        const auto written = std::format_to_n(text.data(), text.size() - 1, "feedback on '{}' missed TR {}; the sequence kept its state", name, tr);
        event.setMessage(std::string_view(text.data(), static_cast<std::size_t>(written.size)));
        publishControlEvent(event);
    }

    /** The pose the motion script gives the head in TR @p tr. */
    [[nodiscard]] MRPose pose_at(std::uint64_t tr) const noexcept
    {
        MRPose pose;
        for (const MotionStep& step : m_config.motion) {
            if (step.tr <= tr) {
                pose = step.pose;
            }
        }
        return pose;
    }

    /** Writes one sample of @p values to @p writer; false after an error. */
    bool write_sample(StreamWriter& writer, const double* values, std::size_t channels)
    {
        auto view = writer.beginWrite(1);
        if (!view) {
            reportError(view.error());
            return false;
        }
        for (std::size_t c = 0; c < channels; ++c) {
            std::memcpy(view->part(0).at(c, 0), &values[c], sizeof(double));
        }
        writer.commit(1);
        return true;
    }

    /** Writes the readout of TR @p tr with its segment header; false after an error. */
    bool write_readout(const HardwareBlock& block, const ADCReadout& readout)
    {
        const std::size_t n = m_samples.size();
        auto view = m_kspace->beginWrite(n);
        if (!view) {
            reportError(view.error());
            return false;
        }
        std::size_t s = 0;
        for (std::size_t p = 0; p < view->partCount(); ++p) {
            const SampleBlockWritePart& part = view->part(p);
            for (std::size_t i = 0; i < part.samples; ++i, ++s) {
                std::memcpy(part.at(0, i), &m_samples[s], sizeof(std::complex<float>));
            }
        }
        MRReadoutHeader header = block.header;
        header.monitoredKStart = readout.monitored_k_start;
        header.monitoredKStep = readout.monitored_k_step;
        SegmentHeader segment;
        segment.firstSample = view->firstSample();
        segment.sampleCount = static_cast<std::uint32_t>(n);
        segment.flags = static_cast<std::uint32_t>(header.flags);
        segment.deviceTime = std::llround(static_cast<double>(block.tr_index) * m_config.protocol.repetition_time.si() * 1e9);
        segment.counter = block.tr_index;
        if (StreamError pushed = m_kspace->pushSegment(segment, std::as_bytes(std::span(&header, 1))); !pushed.ok()) {
            reportError(pushed);
            return false;
        }
        m_kspace->commit(n);
        return true;
    }

    void finish_streams()
    {
        m_kspace->finish();
        m_tracker->finish();
        m_sequenceStream->finish();
        m_pmc.capture->finish();
        m_rf.capture->finish();
    }

    void run()
    {
        const FLASHProtocol& protocol = m_config.protocol;
        const auto matrix = static_cast<std::uint64_t>(protocol.matrix);
        const std::uint64_t total = m_config.frames * matrix;
        Clock::time_point origin = Clock::now();
        std::uint64_t originTR = m_tr;
        const auto at = [&origin, &originTR, &protocol](std::uint64_t tr, double seconds) {
            const double offset = static_cast<double>(tr - originTR) * protocol.repetition_time.si() + seconds;
            return origin + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(offset));
        };
        HardwareBlock block;
        while (!m_stop.load(std::memory_order_acquire)) {
            if (total > 0 && m_tr >= total) {
                finish_streams();
                return;
            }
            if (!m_scanning.load(std::memory_order_relaxed)) {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_wake.wait_for(lock, std::chrono::milliseconds(5), [this] { return m_stop.load(std::memory_order_acquire) || m_scanning.load(std::memory_order_relaxed); });
                origin = Clock::now();
                originTR = m_tr;
                continue;
            }
            // The fixed point before the TR: the feedback of this TR is what the client committed by now
            if (m_config.pacing == Pacing::Realtime && !sleep_until(at(m_tr, -m_config.feedbackLead))) {
                return;
            }
            bool late = false;
            for (const auto& [stream, channels, name] : {std::tuple{&m_pmc, std::size_t{7}, "pmc"}, std::tuple{&m_rf, std::size_t{2}, "rf"}}) {
                if (m_config.pacing == Pacing::Lockstep && m_tr > 0) {
                    wait_for_feedback(*stream, m_tr);
                }
                const bool written = stream->capture->output().stats().committed > 0;
                if (play_feedback(*stream, channels)) {
                    if (stream == &m_pmc && m_pmcEnabled.load(std::memory_order_relaxed)) {
                        const MRPose pose{{stream->values[1], stream->values[2], stream->values[3]}, {stream->values[4], stream->values[5], stream->values[6]}};
                        m_sequence.set_rotation(rotation_from_pose(pose));
                        m_sequence.set_fov_offset(pose.translation);
                    } else if (stream == &m_rf) {
                        m_sequence.set_flip_request(degrees(stream->values[1]));
                    }
                } else if (written && m_tr > 0) {
                    ++stream->late;
                    late = true;
                    report_late(name, m_tr);
                }
            }
            apply_controls(m_tr);
            for (const MotionStep& step : m_config.motion) {
                if (step.tr == m_tr) {
                    m_simulator.move_head(step.pose);
                }
            }
            const DispatchTelemetry telemetry = m_sequence.dispatch(m_tr, block);
            ADCReadout readout{std::span(m_samples), {}, {}};
            m_simulator.execute(block, readout);
            if (m_config.pacing == Pacing::Realtime) {
                const double adcEnd = static_cast<double>(block.adc.start + block.adc.samples * block.adc.dwell) * block.raster.si();
                if (!sleep_until(at(m_tr, adcEnd))) {
                    return;
                }
            }
            if (!write_readout(block, readout)) {
                return;
            }
            // The tracker's reading at the end of the TR: the pose of the next TR, with its noise
            std::array<double, 6> pose{};
            const MRPose next = pose_at(m_tr + 1);
            for (std::size_t i = 0; i < 3; ++i) {
                pose[i] = next.quaternion[i] + m_config.trackerNoise * 1e-3 * m_trackerNoise.next();
                pose[3 + i] = next.translation[i] + m_config.trackerNoise * 1e-3 * m_trackerNoise.next();
            }
            std::array<double, SeqChannels> played{};
            played[SeqFlip] = telemetry.flip_deg;
            played[SeqEchoTime] = telemetry.te_us * 1e-6;
            played[SeqRFDuration] = telemetry.rf_us * 1e-6;
            played[SeqPeakGradient] = telemetry.peak_gradient;
            played[SeqPeakSlew] = telemetry.peak_slew;
            played[SeqYaw] = telemetry.yaw_deg;
            played[SeqRecomputed] = telemetry.recomputed;
            played[SeqLate] = late ? 1.0 : 0.0;
            // The status before the samples: a reader that sees this TR's samples also reads its echo time and count
            m_echoTimeMs.store(telemetry.te_us * 1e-3, std::memory_order_relaxed);
            m_played.store(m_tr + 1, std::memory_order_relaxed);
            if (!write_sample(*m_tracker, pose.data(), pose.size()) || !write_sample(*m_sequenceStream, played.data(), played.size())) {
                return;
            }
            ++m_tr;
            if (m_tr % matrix == 0) {
                DeviceControlEvent event;
                event.kind = DeviceControlEventKind::Status;
                event.control = kTRIndex;
                event.value = static_cast<std::int64_t>(m_tr);
                event.sample = m_tr * matrix;
                publishControlEvent(event);
            }
        }
    }

    Config m_config;
    std::string m_uri;
    BrainPhantom m_phantom;
    BlochSimulator m_simulator;
    FLASHSequence m_sequence;
    PortableGaussianNoise m_trackerNoise;
    std::vector<std::complex<float>> m_samples;
    StreamWriter* m_kspace = nullptr;
    StreamWriter* m_tracker = nullptr;
    StreamWriter* m_sequenceStream = nullptr;
    FeedbackStream m_pmc;
    FeedbackStream m_rf;
    std::uint64_t m_tr = 0; // next TR; owned by the device thread while it runs
    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_running{false};
    // Controls, written on the control path and taken at the next TR boundary
    std::atomic<double> m_flipDeg;
    std::atomic<double> m_maxFlipDeg;
    std::atomic<double> m_teMs;
    std::atomic<double> m_dwellUs;
    std::atomic<bool> m_pmcEnabled{true};
    std::atomic<bool> m_scanning{true};
    std::atomic<bool> m_controlsChanged{false};
    // Status
    std::atomic<std::uint64_t> m_played{0};
    std::atomic<std::uint64_t> m_lateTotal{0};
    std::atomic<double> m_echoTimeMs{0.0};
};

DeviceSchemeInfo scheme_info()
{
    DeviceSchemeInfo info;
    info.scheme = "blochsim";
    info.description = "An MR scanner simulated by the Bloch equations: a reactive FLASH sequence plays on a brain phantom and streams complex k-space "
                       "readouts with their trajectory; the head pose (pmc) and a flip-angle request (rf) feed back through output streams at every TR.";
    info.exampleUri = "blochsim://?matrix=32";
    info.parameters = {
        {"matrix", "int", "32", "Readout samples and phase-encode lines (even, 8 to 256)."},
        {"fov", "double", "220", "Field of view in mm."},
        {"slice", "double", "5", "Slice thickness in mm."},
        {"tr", "double", "10", "Repetition time in ms."},
        {"te", "double", "0", "Echo time in ms; 0 plays the shortest the gradients allow."},
        {"flip", "double", "15", "Flip angle in degrees."},
        {"max_flip", "double", "90", "Largest flip angle a request on the rf stream may set."},
        {"dwell", "int", "1", "Gradient rasters per readout sample."},
        {"raster", "double", "10", "Gradient raster in us."},
        {"gmax", "double", "40", "Gradient amplitude limit per axis in mT/m."},
        {"smax", "double", "150", "Slew-rate limit per axis in T/m/s."},
        {"b1", "double", "15", "Peak RF amplitude in uT."},
        {"sequence", "enum:flash", "flash", "The pulse sequence: flash, a spoiled gradient echo."},
        {"noise", "double", "0.1", "Thermal noise per real and imaginary part of a sample."},
        {"seed", "int", "0", "Seed of the noise; equal seeds give equal data."},
        {"motion", "string", "", "Head motion: steps tr:yaw[:pitch[:roll[:x[:y[:z]]]]] (degrees, mm) separated by ';', e.g. 7:15."},
        {"tracker_noise", "double", "0", "Noise of the tracker in mm and in units of 1e-3 of the quaternion."},
        {"frames", "int", "0", "Images to acquire, then end of stream; 0 runs until stopped."},
        {"pacing", "enum:realtime|lockstep|free", "realtime",
         "realtime plays one TR per TR; lockstep runs as fast as possible and waits for the feedback of every TR once a client writes it "
         "(deterministic); free never waits."},
        {"feedback_lead", "double", "1", "Realtime: ms before each TR at which the sequence reads the feedback."},
        {"lockstep_timeout", "double", "1000", "Lockstep: longest wait for the feedback of a TR in ms."},
        {"cpus", "string", "", "Comma-separated CPUs for the scanner thread."},
        {"priority", "string", "normal", "Scanner thread priority: normal, high or realtime."},
    };
    return info;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

StreamError mne::register_blochsim_scheme()
{
    static const StreamError result = DeviceRegistry::instance().registerScheme(scheme_info(), &BlochSimBackend::open);
    return result;
}
