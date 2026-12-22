//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     recording_output.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of RecordingOutput.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "recording_output.h"
#include <mne/acq/fiff/fiff_recorder.h>
#include <mne/acq/fiff/recording_session.h>
#include <mne/acq/fiff/stream_info_conversion.h>
#include <mne/base/string_utils.h>
#include <mne/acq/sample_convert.h>
#include <mne/acq/sample_stream.h>
#include <mne/acq/stream_info.h>
#include <mne/core/info.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <mutex>
#include <system_error>
#include <tuple>
#include <utility>
#include <variant>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr double kMiB = 1048576.0;
constexpr double kMaxSplitMiB = 2048.0; // FIFF positions are int32
constexpr std::size_t kMinRingSamples = 4096;

/** @return The stream description of the node's ring: the input's channels in physical units, as float64. */
StreamInfo ring_info(const SignalInfo& input)
{
    StreamInfo info;
    if (input.info && std::ssize(input.info->chs) == input.channels) {
        info = from_info(*input.info, SampleFormat::Float64);
        // The ring holds physical values: calibration 1, so the file stores them as they are
        for (StreamChannelInfo& channel : info.channels) {
            channel.scale = 1.0;
            channel.offset = 0.0;
            channel.unitExponent = 0;
        }
    } else {
        info.channels.resize(static_cast<std::size_t>(input.channels));
        for (std::size_t i = 0; i < info.channels.size(); ++i) {
            info.channels[i].name = std::format("CH {:03}", i + 1);
        }
    }
    info.name = "recording";
    info.direction = StreamDirection::Input;
    info.format = SampleFormat::Float64;
    info.layout = SampleLayout::Interleaved;
    info.sfreq = input.sfreq;
    info.replayFirstSample = input.replay_first_sample;
    return info;
}

} // namespace

//=============================================================================================================
// DEFINE PRIVATE IMPLEMENTATION
//=============================================================================================================

struct RecordingOutput::Impl
{
    mutable std::mutex mutex; /**< Everything on the control path. */
    Settings settings;
    std::unique_ptr<StreamWriter> writer; /**< Created by prepare(); written by process(). */
    Eigen::Index channels = 0;
    double sfreq = 0.0;

    RecordingSession session;
    bool deviceSession = false;
    std::optional<SampleStream> eventStream;
    std::size_t eventIndex = 0;
    FIFFRecorder recorder;                           /**< The open recording, or an empty recorder. */
    std::string file;                                /**< File of the current or last recording. */
    std::vector<std::string> files;                  /**< Parts of the last finished recording. */
    FIFFRecorderStats finished;                      /**< Counters of the last finished recording. */
    std::string error;                               /**< First error of the last recording. */
    std::uint64_t annotations = 0;                   /**< Text annotations of the current or last recording. */
    double elapsedBefore = 0.0;                      /**< Seconds recorded before the current stretch. */
    std::chrono::steady_clock::time_point stretch{}; /**< Start of the current stretch of recording. */

    std::atomic<RecordingOutputState> state{RecordingOutputState::Idle};
    std::atomic<std::int64_t> offset{0}; /**< Input sample index minus ring sample index, of the last block written. */

    /** Progress of a session on the event stream's sample axis. */
    void session_progress(FIFFRecorderStats& stats, std::vector<std::string>& paths) const
    {
        stats = {};
        paths.clear();
        const auto modalities = session.modalities();
        for (std::size_t i = 0; i < modalities.size(); ++i) {
            const auto& modality = modalities[i];
            if (i == eventIndex) {
                stats.firstSample = modality.stats.firstSample;
                stats.samples = modality.stats.samples;
            }
            stats.lost += modality.stats.lost;
            stats.bytes += modality.stats.bytes;
            for (const auto& part : session.recorder(i).files()) {
                paths.push_back(utf8_from_path(part));
            }
        }
    }

    void begin_recording(std::string path)
    {
        deviceSession = eventStream.has_value();
        file = std::move(path);
        files.clear();
        finished = {};
        error.clear();
        annotations = 0;
        elapsedBefore = 0.0;
        stretch = std::chrono::steady_clock::now();
        state.store(RecordingOutputState::Recording, std::memory_order_release);
    }

    /** @return Seconds recorded so far; with the mutex held. */
    [[nodiscard]] double elapsed() const
    {
        const double running = state.load() == RecordingOutputState::Recording ? std::chrono::duration<double>(std::chrono::steady_clock::now() - stretch).count() : 0.0;
        return elapsedBefore + running;
    }

    /** Adds an annotation at a ring sample; with the mutex held. */
    void note(std::uint64_t sample, std::uint64_t duration, std::string text)
    {
        if (recorder.annotate(sample, duration, std::move(text)).ok()) {
            ++annotations;
        }
    }
};

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string_view mne::to_string(RecordingOutputState state) noexcept
{
    switch (state) {
        case RecordingOutputState::Recording:
            return "recording";
        case RecordingOutputState::Paused:
            return "paused";
        case RecordingOutputState::Idle:
            break;
    }
    return "idle";
}

//=============================================================================================================

JSONObject RecordingStatus::to_json() const
{
    JSONObject json;
    json["state"] = to_string(state);
    json["file"] = file;
    if (session) {
        json["session"] = true;
    }
    json["files"] = JSONArray::from_string_list(files);
    json["first_sample"] = static_cast<std::int64_t>(first_sample);
    json["samples"] = static_cast<std::int64_t>(samples);
    json["lost"] = static_cast<std::int64_t>(lost);
    json["bytes"] = static_cast<std::int64_t>(bytes);
    json["annotations"] = static_cast<std::int64_t>(annotations);
    json["elapsed"] = elapsed;
    json["free_bytes"] = static_cast<std::int64_t>(free_bytes);
    json["error"] = error;
    return json;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

RecordingOutput::RecordingOutput(Settings settings)
: m_impl(std::make_unique<Impl>())
{
    m_impl->settings = std::move(settings);
}

//=============================================================================================================

RecordingOutput::~RecordingOutput()
{
    if (m_impl->state.load() != RecordingOutputState::Idle) {
        std::ignore = stop();
    }
}

//=============================================================================================================

NodeSpec RecordingOutput::spec() const
{
    return {.type = "recording_output", .inputs = {"in"}, .outputs = {}, .delay = 0, .allocation_free = true};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> RecordingOutput::prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples)
{
    if (inputs.size() != 1) {
        return engine_error(EngineErrorCode::ShapeMismatch, "a recording output reads one signal");
    }
    const SignalInfo& input = inputs.front();
    if (!(input.sfreq > 0.0) || input.channels < 1) {
        return engine_error(EngineErrorCode::InvalidParameter, "a recording output needs channels and a sampling rate");
    }
    bool startNow = false;
    {
        const std::lock_guard lock(m_impl->mutex);
        Impl& d = *m_impl;
        if (!d.writer || d.channels != input.channels || d.sfreq != input.sfreq) {
            if (d.state.load() != RecordingOutputState::Idle) {
                return engine_error(EngineErrorCode::Busy, "the input of a running recording cannot change; stop it first");
            }
            SampleStreamOptions options;
            const auto ringSamples = static_cast<std::size_t>(std::llround(std::max(1.0, d.settings.ring_seconds) * input.sfreq));
            options.capacitySamples = std::max({kMinRingSamples, ringSamples, static_cast<std::size_t>(2 * max_samples)});
            options.lockMemory = false;
            auto writer = StreamWriter::create(ring_info(input), options);
            if (!writer) {
                return engine_error(EngineErrorCode::Failed, std::format("cannot create the recording ring: {}", writer.error().text()));
            }
            d.writer = std::make_unique<StreamWriter>(std::move(*writer));
            d.channels = input.channels;
            d.sfreq = input.sfreq;
        }
        startNow = d.settings.recording && d.state.load() == RecordingOutputState::Idle && !d.settings.file.empty();
    }
    if (startNow) {
        if (auto started = start(); !started) {
            return std::unexpected(started.error());
        }
    }
    return std::vector<SignalInfo>{};
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
BlockResult RecordingOutput::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept MNE_NONBLOCKING
{
    // StreamWriter calls with a zero timeout never wait; an input ring without a gating reader always has space
    Impl& d = *m_impl;
    if (!d.writer || inputs.size() != 1) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    const BlockView& block = inputs.front();
    if (block.samples() < 1) {
        return {};
    }
    const auto samples = static_cast<std::size_t>(block.samples());
    auto view = d.writer->beginWrite(samples, std::chrono::nanoseconds(0));
    if (!view) {
        return {};
    }
    const bool encoded = static_cast<bool>(encode(StridedMatrixRef<const double>::columnMajor(block.data().data(), static_cast<std::size_t>(d.channels), samples), *view));
    d.offset.store(static_cast<std::int64_t>(block.first_sample()) - static_cast<std::int64_t>(view->firstSample()), std::memory_order_release);
    d.writer->commit(encoded ? view->sampleCount() : 0);
    return {};
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

void RecordingOutput::reset() noexcept
{
}

//=============================================================================================================

EngineExpected<void> RecordingOutput::start(std::string file, RecordingHeadInfo head)
{
    const std::lock_guard lock(m_impl->mutex);
    Impl& d = *m_impl;
    if (!d.writer) {
        return engine_error(EngineErrorCode::NotPrepared, "the recording output has not seen its input yet; start the graph first");
    }
    if (d.state.load() != RecordingOutputState::Idle) {
        return engine_error(EngineErrorCode::Busy, std::format("a recording to {} runs already", d.file));
    }
    std::string path = file.empty() ? d.settings.file : std::move(file);
    if (path.empty()) {
        return engine_error(EngineErrorCode::InvalidParameter, "a recording needs a file");
    }
    std::error_code ignored;
    if (const std::filesystem::path parent = std::filesystem::path(path).parent_path(); !parent.empty()) {
        std::filesystem::create_directories(parent, ignored);
    }
    FIFFRecorderOptions options;
    options.splitBytes = static_cast<std::uint64_t>(std::clamp(d.settings.split_size, 1.0, kMaxSplitMiB) * kMiB);
    options.device.device = "MNE-CPP engine";
    options.dig = std::move(head.dig);
    options.devHeadT = std::move(head.dev_head_t);
    auto recorder = FIFFRecorder::start(d.writer->stream(), path, options);
    if (!recorder) {
        return engine_error(EngineErrorCode::Failed, std::format("cannot record to {}: {}", path, recorder.error().text()));
    }
    d.recorder = std::move(*recorder);
    d.eventStream.reset();
    d.begin_recording(std::move(path));
    return {};
}

//=============================================================================================================

EngineExpected<void> RecordingOutput::start_session(std::span<const SampleStream> streams, const BIDSPath& bids, const RecordingSessionOptions& options)
{
    const std::lock_guard lock(m_impl->mutex);
    Impl& d = *m_impl;
    if (d.state.load() != RecordingOutputState::Idle) {
        return engine_error(EngineErrorCode::Busy, std::format("a recording to {} runs already", d.file));
    }
    auto session = RecordingSession::start(streams, bids, options);
    if (!session) {
        return engine_error(EngineErrorCode::Failed, session.error().text());
    }
    d.eventIndex = options.eventStream;
    d.eventStream = streams[d.eventIndex];
    d.session = std::move(*session);
    d.begin_recording(utf8_from_path(d.session.modalities()[d.eventIndex].file));
    return {};
}

//=============================================================================================================

EngineExpected<void> RecordingOutput::pause()
{
    const std::lock_guard lock(m_impl->mutex);
    Impl& d = *m_impl;
    if (d.state.load() != RecordingOutputState::Recording) {
        return engine_error(EngineErrorCode::InvalidParameter, "the recording output does not record");
    }
    if (d.eventStream) {
        return engine_error(EngineErrorCode::InvalidParameter, "a BIDS session records continuous device clocks; stop it to start another run");
    }
    const auto at = d.recorder.setPaused(true);
    if (!at) {
        return engine_error(EngineErrorCode::Failed, at.error().text());
    }
    d.elapsedBefore = d.elapsed();
    d.state.store(RecordingOutputState::Paused, std::memory_order_release);
    d.note(*at, 0, "recording paused");
    return {};
}

//=============================================================================================================

EngineExpected<void> RecordingOutput::resume()
{
    const std::lock_guard lock(m_impl->mutex);
    Impl& d = *m_impl;
    if (d.state.load() != RecordingOutputState::Paused) {
        return engine_error(EngineErrorCode::InvalidParameter, "the recording output is not paused");
    }
    const auto at = d.recorder.setPaused(false);
    if (!at) {
        return engine_error(EngineErrorCode::Failed, at.error().text());
    }
    d.note(*at, 0, "recording resumed");
    d.stretch = std::chrono::steady_clock::now();
    d.state.store(RecordingOutputState::Recording, std::memory_order_release);
    return {};
}

//=============================================================================================================

EngineExpected<RecordingStatus> RecordingOutput::stop()
{
    {
        const std::lock_guard lock(m_impl->mutex);
        Impl& d = *m_impl;
        if (d.state.load() == RecordingOutputState::Idle) {
            return engine_error(EngineErrorCode::InvalidParameter, "the recording output does not record");
        }
        d.elapsedBefore = d.elapsed();
        d.state.store(RecordingOutputState::Idle, std::memory_order_release);
        const StreamError stopped = d.eventStream ? d.session.stop() : d.recorder.stop();
        if (d.eventStream) {
            d.session_progress(d.finished, d.files);
            d.session = RecordingSession();
            d.eventStream.reset();
        } else {
            d.finished = d.recorder.stats();
            d.files = d.recorder.files();
            d.recorder = FIFFRecorder();
        }
        if (!stopped.ok()) {
            d.error = stopped.text();
            return engine_error(EngineErrorCode::Failed, std::format("the recording to {} failed: {}", d.file, d.error));
        }
    }
    return status();
}

//=============================================================================================================

EngineExpected<void> RecordingOutput::annotate(std::string text, std::uint64_t sample, std::uint64_t duration)
{
    const std::lock_guard lock(m_impl->mutex);
    Impl& d = *m_impl;
    if (d.state.load() == RecordingOutputState::Idle) {
        return engine_error(EngineErrorCode::InvalidParameter, "the recording output does not record");
    }
    std::uint64_t at = d.eventStream ? d.eventStream->stats().committed : d.writer->stream().stats().committed;
    if (sample != kLatest && d.eventStream) {
        at = sample;
    } else if (sample != kLatest) {
        const std::int64_t mapped = static_cast<std::int64_t>(sample) - d.offset.load(std::memory_order_acquire);
        at = std::min(at, static_cast<std::uint64_t>(std::max<std::int64_t>(mapped, 0)));
    }
    const StreamError added = d.eventStream ? d.session.annotate(at, duration, std::move(text)) : d.recorder.annotate(at, duration, std::move(text));
    if (!added.ok()) {
        return engine_error(EngineErrorCode::Failed, std::format("cannot annotate the recording: {}", added.text()));
    }
    ++d.annotations;
    return {};
}

//=============================================================================================================

RecordingStatus RecordingOutput::status() const
{
    const std::lock_guard lock(m_impl->mutex);
    const Impl& d = *m_impl;
    RecordingStatus status;
    status.state = d.state.load();
    status.file = d.file;
    const bool open = status.state != RecordingOutputState::Idle;
    FIFFRecorderStats stats;
    status.session = d.deviceSession;
    if (open && status.session) {
        d.session_progress(stats, status.files);
    } else {
        stats = open ? d.recorder.stats() : d.finished;
        status.files = open ? d.recorder.files() : d.files;
    }
    status.first_sample = stats.firstSample;
    status.samples = stats.samples;
    status.lost = stats.lost;
    status.bytes = stats.bytes;
    status.annotations = d.annotations;
    status.elapsed = d.elapsed();
    status.error = d.error;
    if (!d.file.empty()) {
        std::error_code error;
        std::filesystem::path dir = std::filesystem::absolute(path_from_utf8(d.file), error).parent_path();
        const std::filesystem::space_info space = std::filesystem::space(dir, error);
        status.free_bytes = error ? 0 : static_cast<std::uint64_t>(space.available);
    }
    return status;
}

//=============================================================================================================

RecordingOutput::Settings RecordingOutput::settings() const
{
    const std::lock_guard lock(m_impl->mutex);
    Settings settings = m_impl->settings;
    settings.recording = m_impl->state.load() != RecordingOutputState::Idle;
    return settings;
}

//=============================================================================================================

std::vector<NodeParameterInfo> RecordingOutput::parameter_infos()
{
    std::vector<NodeParameterInfo> infos;
    infos.reserve(3);
    infos.push_back({.id = "file",
                     .label = "File",
                     .group = "Recording",
                     .description = "FIFF file of the next recording; further parts are created next to it.",
                     .type = NodeParameterType::Text,
                     .default_value = std::string(),
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "split_size",
                     .label = "Split size",
                     .group = "Recording",
                     .description = "Size at which the file of the next recording is split.",
                     .type = NodeParameterType::Double,
                     .unit = "MiB",
                     .minimum = 1.0,
                     .maximum = kMaxSplitMiB,
                     .step = 64.0,
                     .default_value = kMaxSplitMiB,
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "recording",
                     .label = "Recording",
                     .group = "Recording",
                     .description = "Whether the input is recorded; switching it on starts a recording to the file, off stops it.",
                     .type = NodeParameterType::Bool,
                     .default_value = false,
                     .apply = ParameterApply::Immediate});
    return infos;
}

//=============================================================================================================

std::vector<NodeParameterInfo> RecordingOutput::parameters() const
{
    return parameter_infos();
}

//=============================================================================================================

EngineExpected<NodeParameterValue> RecordingOutput::parameter(std::string_view id) const
{
    const Settings current = settings();
    if (id == "file") {
        return NodeParameterValue(current.file);
    }
    if (id == "split_size") {
        return NodeParameterValue(current.split_size);
    }
    if (id == "recording") {
        return NodeParameterValue(current.recording);
    }
    return engine_error(EngineErrorCode::InvalidParameter, std::format("a recording output has no parameter '{}'", id));
}

//=============================================================================================================

EngineExpected<std::unique_ptr<ParameterChange>> RecordingOutput::stage_parameter(std::string_view id, const NodeParameterValue& value)
{
    if (id == "recording") {
        const bool on = std::holds_alternative<bool>(value) && std::get<bool>(value);
        const RecordingOutputState state = m_impl->state.load();
        if (on && state == RecordingOutputState::Idle) {
            if (auto started = start(); !started) {
                return std::unexpected(started.error());
            }
        } else if (!on && state != RecordingOutputState::Idle) {
            if (auto stopped = stop(); !stopped) {
                return std::unexpected(stopped.error());
            }
        }
        return std::unique_ptr<ParameterChange>();
    }
    const std::lock_guard lock(m_impl->mutex);
    if (id == "file" && std::holds_alternative<std::string>(value)) {
        m_impl->settings.file = std::get<std::string>(value);
    } else if (id == "split_size" && std::holds_alternative<double>(value)) {
        m_impl->settings.split_size = std::get<double>(value);
    } else {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("a recording output has no parameter '{}'", id));
    }
    return std::unique_ptr<ParameterChange>();
}

//=============================================================================================================

std::vector<PublishedResultInfo> RecordingOutput::published_results() const
{
    return {{.name = "status", .kind = ResultKind::Other, .description = "State, files, samples, elapsed time and free disk space of the recording."}};
}

//=============================================================================================================

EngineExpected<JSONObject> RecordingOutput::result_summary(std::string_view name) const
{
    if (name != "status") {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("a recording output publishes no result '{}'", name));
    }
    return status().to_json();
}
