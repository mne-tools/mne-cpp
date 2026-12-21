//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     recording_session.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    RecordingSession: one BIDS StreamRecorder per modality, the events mapped onto every stream's samples.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "recording_session.h"
#include <mne/acq/clock_model.h>
#include <mne/acq/stream_info.h>
#include <mne/acq/stream_timebase.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdint>
#include <memory>
#include <atomic>
#include <set>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL
//=============================================================================================================

namespace
{

/** The BIDS datatype and file extension of a stream's modality (D69). */
std::pair<std::string, std::string> modality_of(const StreamInfo& info, SessionEegFormat eeg)
{
    std::size_t meg = 0;
    std::size_t nirs = 0;
    for (const StreamChannelInfo& c : info.channels) {
        meg += c.kind == StreamChannelKind::Meg || c.kind == StreamChannelKind::Opm ? 1U : 0U;
        nirs += c.kind == StreamChannelKind::Fnirs ? 1U : 0U;
    }
    if (meg > 0) {
        return {"meg", ".fif"};
    }
    if (nirs > 0 && nirs * 2 >= info.channels.size()) {
        return {"nirs", ".snirf"};
    }
    switch (eeg) {
        case SessionEegFormat::BrainVision:
            return {"eeg", ".vhdr"};
        case SessionEegFormat::EDF:
            return {"eeg", ".edf"};
        case SessionEegFormat::BDF:
            return {"eeg", ".bdf"};
        case SessionEegFormat::FIFF:
            break;
    }
    return {"meg", ".fif"}; // BIDS stores FIFF under meg, whatever the channel types
}

} // namespace

//=============================================================================================================
// DEFINE PRIVATE IMPLEMENTATION
//=============================================================================================================

struct RecordingSession::Impl
{
    std::vector<SampleStream> streams;
    std::vector<StreamRecorder> recorders;
    std::vector<std::string> datatypes;
    std::size_t eventStream = 0;
    std::atomic<bool> stopped{false};

    /** The sample of stream @p to at or after the instant of sample @p sample of the event stream. */
    std::uint64_t map_onset(std::size_t to, std::uint64_t sample) const
    {
        const SampleStream& from = streams[eventStream];
        if (const auto exact = map_sample_exact(from.timebase(), streams[to].timebase(), sample, 0, SampleRounding::Ceil)) {
            return *exact;
        }
        return map_sample(from.clock(), streams[to].clock(), sample);
    }

    /** The samples of stream @p to within the span [sample, sample + duration) of the event stream. */
    std::uint64_t map_duration(std::size_t to, std::uint64_t sample, std::uint64_t duration) const
    {
        if (duration == 0) {
            return 0;
        }
        const SampleStream& from = streams[eventStream];
        if (const auto range = map_range_exact(from.timebase(), streams[to].timebase(), sample, sample + duration)) {
            return range->end - range->first;
        }
        const std::uint64_t first = map_sample(from.clock(), streams[to].clock(), sample);
        const std::uint64_t end = map_sample(from.clock(), streams[to].clock(), sample + duration);
        return end > first ? end - first : 0;
    }
};

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

StreamExpected<RecordingSession> RecordingSession::start(std::span<const SampleStream> streams, const BIDSPath& bids,
                                                         const RecordingSessionOptions& options)
{
    if (streams.empty()) {
        return StreamError(StreamErrorCode::InvalidParameter, "a session records at least one stream");
    }
    if (options.eventStream >= streams.size()) {
        return StreamError(StreamErrorCode::InvalidParameter, "the event stream is not a stream of the session");
    }
    auto impl = std::make_unique<Impl>();
    impl->eventStream = options.eventStream;
    std::set<std::string> taken;
    std::vector<std::string> extensions;
    for (std::size_t i = 0; i < streams.size(); ++i) {
        const auto info = streams[i].info();
        if (!info) {
            return StreamError(StreamErrorCode::InvalidState, "the stream has no description");
        }
        auto [datatype, extension] = modality_of(*info, options.eeg);
        if (!taken.insert(datatype).second) {
            return StreamError(StreamErrorCode::InvalidParameter, "two streams of the session are stored as " + datatype);
        }
        impl->datatypes.push_back(datatype);
        extensions.push_back(extension);
    }
    for (std::size_t i = 0; i < streams.size(); ++i) {
        const auto& extension = extensions[i];
        BIDSPath path = bids;
        path.set_extension(extension);
        StreamRecorderOptions recorder;
        recorder.bufferSamples = options.bufferSamples;
        recorder.directIo = options.directIo;
        recorder.thread = options.thread;
        recorder.datasetName = options.datasetName;
        recorder.stimChannel = extension == ".fif"; // MNE's convention for FIFF
        if (extension == ".fif") {
            recorder.dig = options.dig;
            recorder.devHeadT = options.devHeadT;
        }
        recorder.streamEvents = i == options.eventStream;
        recorder.closeAtEndOfStream = false; // the events of the event stream come at stop()
        if (i < options.devices.size()) {
            recorder.device = options.devices[i];
        }
        auto started = StreamRecorder::start(streams[i], path, recorder);
        if (!started) {
            return started.error(); // the recorders started so far stop in their destructors
        }
        impl->streams.push_back(streams[i]);
        impl->recorders.push_back(std::move(*started));
    }
    return RecordingSession(std::move(impl));
}

//=============================================================================================================

RecordingSession::RecordingSession() noexcept = default;

//=============================================================================================================

RecordingSession::RecordingSession(std::unique_ptr<Impl> impl) noexcept
: m_pImpl(std::move(impl))
{
}

//=============================================================================================================

RecordingSession::~RecordingSession()
{
    stop();
}

//=============================================================================================================

RecordingSession::RecordingSession(RecordingSession&& other) noexcept = default;

//=============================================================================================================

RecordingSession& RecordingSession::operator=(RecordingSession&& other) noexcept
{
    if (this != &other) {
        stop();
        m_pImpl = std::move(other.m_pImpl);
    }
    return *this;
}

//=============================================================================================================

bool RecordingSession::isRecording() const noexcept
{
    return m_pImpl && !m_pImpl->stopped;
}

//=============================================================================================================

StreamError RecordingSession::stop()
{
    if (!m_pImpl || m_pImpl->stopped.exchange(true)) {
        return {};
    }
    Impl& d = *m_pImpl;
    // The event stream first: then its events are complete.
    StreamError error = d.recorders[d.eventStream].stop();
    const std::vector<RecorderEvent> events = d.recorders[d.eventStream].events();
    for (std::size_t i = 0; i < d.recorders.size(); ++i) {
        if (i == d.eventStream) {
            continue;
        }
        StreamRecorder& recorder = d.recorders[i];
        for (const RecorderEvent& e : events) {
            const std::uint64_t sample = d.map_onset(i, e.sample);
            const std::uint64_t duration = d.map_duration(i, e.sample, e.duration);
            const StreamError mapped = e.text ? recorder.annotate(sample, duration, e.description)
                                              : recorder.addEvent({sample, static_cast<std::uint32_t>(std::min<std::uint64_t>(duration, UINT32_MAX)), e.code});
            if (!mapped.ok() && error.ok()) {
                error = mapped;
            }
        }
        if (StreamError e = recorder.stop(); !e.ok() && error.ok()) {
            error = e;
        }
    }
    return error;
}

//=============================================================================================================

StreamError RecordingSession::annotate(std::uint64_t sample, std::uint64_t duration, std::string description)
{
    if (!m_pImpl || m_pImpl->stopped) {
        return StreamError(StreamErrorCode::InvalidState, "the session does not record");
    }
    return m_pImpl->recorders[m_pImpl->eventStream].annotate(sample, duration, std::move(description));
}

//=============================================================================================================

std::vector<SessionModality> RecordingSession::modalities() const
{
    std::vector<SessionModality> out;
    if (!m_pImpl) {
        return out;
    }
    for (std::size_t i = 0; i < m_pImpl->recorders.size(); ++i) {
        const auto files = m_pImpl->recorders[i].files();
        out.push_back({m_pImpl->datatypes[i], files.empty() ? std::filesystem::path() : files.front(), m_pImpl->recorders[i].stats()});
    }
    return out;
}

//=============================================================================================================

const StreamRecorder& RecordingSession::recorder(std::size_t index) const
{
    return m_pImpl->recorders.at(index);
}
