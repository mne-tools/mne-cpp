//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     recording_session.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    RecordingSession: a multimodal recording as one BIDS session, one StreamRecorder per modality (D69).
 *
 * Every stream of the session is recorded by its own StreamRecorder into its own file of one BIDS session
 * (sub-&lt;subject&gt;[/ses-&lt;session&gt;]/&lt;datatype&gt;/), at its own rate, in the format of its modality (D69): MEG to
 * FIFF (meg), EEG to FIFF by default (stored under meg, as BIDS stores FIFF) or to BrainVision, EDF or BDF (eeg),
 * fNIRS to SNIRF (nirs). Each recorder writes the sidecars of its file (channels.tsv, events.tsv, the datatype's
 * JSON; optodes.tsv for fNIRS) and its row of the session's shared scans.tsv, as mne-bids does.
 *
 * The events are shared: those of one stream (RecordingSessionOptions::eventStream, by default the first) and the
 * annotations of annotate() go into every modality, each on its own samples. A stream of the same PhaseLocked clock
 * domain gets them exactly through map_sample_exact() (the first of its samples at or after the event's instant) and
 * map_range_exact() (the samples of the event's span), integer arithmetic only (T2.15); other streams through their
 * clock models (map_sample()). The other modalities receive them when the session stops, before their files are
 * closed, so until then (and after a crash) only the event stream's file holds them.
 *
 * @code
 * auto device = mne::AcquisitionDevice::open("synthetic://?eeg=32&fnirs=8&sfreq=1000");
 * mne::BIDSPath bids("/data/bids", "01", "1", "oddball");
 * auto session = mne::RecordingSession::start(device->streams(), bids);
 * device->start();
 * // ... acquire ...
 * device->stop();
 * session->stop(); // sub-01/ses-1/meg/..._meg.fif, sub-01/ses-1/nirs/..._nirs.snirf, scans.tsv, events.tsv, ...
 * @endcode
 */

#ifndef ACQ_FIFF_RECORDING_SESSION_H
#define ACQ_FIFF_RECORDING_SESSION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acq_fiff_global.h"
#include "stream_recorder.h"
#include <mne/acq/device_backend.h>
#include <mne/acq/sample_stream.h>
#include <mne/acq/stream_error.h>
#include <mne/acq/thread_policy.h>
#include <mne/core/dig_point_set.h>
#include <mne/core/transform.h>
#include <mne/io/bids/bids_path.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * The format EEG is recorded to in a session (D69).
 *
 * @since 3.0.0
 */
enum class SessionEegFormat : std::uint8_t
{
    FIFF,        /**< FIFF, lossless and MNE-native, stored under the meg datatype as BIDS stores FIFF (the default). */
    BrainVision, /**< BrainVision (float32), BIDS's recommendation for EEG, under eeg. */
    EDF,         /**< EDF+ (16 bit), under eeg. */
    BDF          /**< BDF+ (24 bit), under eeg. */
};

//=============================================================================================================
/**
 * Options of a session; fixed at start().
 *
 * @snippet ex_acq_record/main.cpp acq_record_session
 *
 * @since 3.0.0
 */
struct RecordingSessionOptions
{
    SessionEegFormat eeg = SessionEegFormat::FIFF; /**< The format of EEG streams. */
    std::size_t eventStream = 0;                   /**< The stream whose events every modality gets. */
    std::size_t bufferSamples = 0;                 /**< Samples per block of every recorder; 0 = 1 s of its stream. */
    bool directIo = true;                          /**< Bypass the page cache where the format allows it. */
    ThreadPolicy thread;                           /**< Placement and priority of the recorders' reader threads. */
    std::string datasetName;                       /**< Name in a newly created dataset_description.json. */
    std::optional<DigPointSet> dig;                /**< Head digitization to use in FIFF. */
    std::optional<Transform> devHeadT;             /**< Device-to-head transform to use in FIFF. */
    std::vector<DeviceDescription> devices;        /**< The device of each stream, in stream order; empty for none. */
};

//=============================================================================================================
/**
 * One modality of a session: its datatype, file and progress.
 *
 * @snippet ex_acq_record/main.cpp acq_record_session
 *
 * @since 3.0.0
 */
struct SessionModality
{
    std::string datatype;       /**< BIDS datatype: meg, eeg or nirs. */
    std::filesystem::path file; /**< The data file (the first split part). */
    StreamRecorderStats stats;  /**< Progress of its recorder. */
};

ACQ_STD_MEMBERS_BEGIN
//=============================================================================================================
/**
 * Records several streams as one BIDS session; see the file description. Move-only; the destructor equals stop().
 *
 * @snippet ex_acq_record/main.cpp acq_record_session
 *
 * @since 3.0.0
 */
class ACQIOSHARED_EXPORT RecordingSession
{
public:
    //=========================================================================================================
    /**
     * Starts recording every stream from its next sample into the BIDS session of @p bids.
     *
     * @param[in] streams   The streams, e.g. AcquisitionDevice::streams(); every one of a different modality.
     * @param[in] bids      Dataset root (created if missing) and entities; subject and task are required.
     * @param[in] options   Formats, the event stream, buffering, devices.
     *
     * @return The session, or InvalidParameter (no stream, an event stream out of range, two streams of one
     *         modality, labels as StreamRecorder::start(const SampleStream&, const BIDSPath&, const StreamRecorderOptions&)
     *         refuses them), or the error of a recorder.
     */
    [[nodiscard]] static StreamExpected<RecordingSession> start(std::span<const SampleStream> streams, const BIDSPath& bids,
                                                                const RecordingSessionOptions& options = {});

    RecordingSession() noexcept;
    ~RecordingSession();
    RecordingSession(RecordingSession&& other) noexcept;
    RecordingSession& operator=(RecordingSession&& other) noexcept;
    RecordingSession(const RecordingSession&) = delete;
    RecordingSession& operator=(const RecordingSession&) = delete;

    /** @return true from start() until stop(). */
    [[nodiscard]] bool isRecording() const noexcept;

    //=========================================================================================================
    /**
     * Stops the event stream's recorder, gives its events and annotations to every other modality on its own samples,
     * and stops the others; every file and sidecar is complete on return. Idempotent.
     *
     * @return The first error of a recorder, or success.
     */
    StreamError stop();

    //=========================================================================================================
    /**
     * Adds a text annotation for every modality. Thread-safe.
     *
     * @param[in] sample        Sample index of the onset in the event stream.
     * @param[in] duration      Duration in samples of the event stream.
     * @param[in] description   The annotation's text.
     *
     * @return As StreamRecorder::annotate().
     */
    StreamError annotate(std::uint64_t sample, std::uint64_t duration, std::string description);

    /** @return The modalities in stream order. */
    [[nodiscard]] std::vector<SessionModality> modalities() const;

    /**
     * @param[in] index   Zero-based stream index in the session.
     * @return Its recorder, e.g. for events() and info().
     */
    [[nodiscard]] const StreamRecorder& recorder(std::size_t index) const;

private:
    struct Impl;
    explicit RecordingSession(std::unique_ptr<Impl> impl) noexcept;

    std::unique_ptr<Impl> m_pImpl;
};
ACQ_STD_MEMBERS_END

} // namespace mne

#endif // ACQ_FIFF_RECORDING_SESSION_H
