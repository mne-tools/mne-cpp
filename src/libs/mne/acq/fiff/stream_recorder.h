//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     stream_recorder.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    StreamRecorder: records any stream into any RawWriter of mne_io (FIFF, BrainVision, EDF+/BDF+, XDF,
 *           SNIRF), optionally as BIDS, while it is acquired.
 *
 * The recorder consumes the stream through its own Lossless reader, so it never slows the producer; if the
 * disk cannot keep up, the reader loses samples instead and the recorder writes them as zeros under a
 * BAD_ACQ_SKIP annotation, which keeps the file's sample axis that of the stream.
 *
 * Two threads and two buffers: the reader thread copies the ring's samples in their native format into one
 * buffer of RawWriterOptions::bufferSamples while the writer thread encodes the other one and hands it to the
 * writer. Encoding is decode_part() of sample_convert.h (format conversion, transposition and scaling in one
 * vectorised pass) into a channels x samples matrix that the writer appends as a RawBlockView, without a further
 * copy: float for int16, packed int24 and float32 samples, double for int32 and float64, each exact. FIFF has
 * one calibration per channel and no offset, so the Info given to the writer has cal = scale * 10^unitExponent;
 * a stream with a non-zero offset or digital bits in its words is recorded as float64 physical values
 * (raw * scale + offset, the analog part of the words) with that power of ten as calibration instead. The
 * calibration is that of the stream's metadata when recording starts.
 *
 * Events become annotations (label from StreamInfo::eventLabels, or the code) and, with
 * StreamRecorderOptions::stimChannel and a stream without a stim channel of its own, the extra stim channel
 * "STI 101" carrying each code for the event's duration. The measurement date is the UTC time of stream
 * sample 0 from the stream's clock model; the device and the clock provenance (clock domain, timebase and lock
 * state, clock source) go into the device info and the description of the measurement info. Every block carries
 * the stream clock's time of its first sample, which formats with time stamps (XDF) keep.
 *
 * What the file keeps (resolution, crash safety, splitting, aligned direct I/O) is the writer's: see
 * RawWriter::capabilities(). With RawWriterOptions::durable every block is on disk before the next one is
 * encoded.
 *
 * @code
 * auto device = mne::AcquisitionDevice::open("synthetic://?eeg=32&sfreq=1000");
 * mne::StreamRecorderOptions options;
 * options.device = device->description();
 * auto recorder = mne::StreamRecorder::start(device->stream(), "/data/session.vhdr", options);
 * device->start();
 * // ... acquire ...
 * device->stop();
 * recorder->stop(); // everything committed until now is on disk; mne.io.read_raw_brainvision reads it
 * @endcode
 */

#ifndef ACQ_FIFF_STREAM_RECORDER_H
#define ACQ_FIFF_STREAM_RECORDER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acq_fiff_global.h"
#include <mne/acq/device_backend.h>
#include <mne/acq/sample_stream.h>
#include <mne/acq/stream_error.h>
#include <mne/acq/thread_policy.h>
#include <mne/core/dig_point_set.h>
#include <mne/core/info.h>
#include <mne/core/transform.h>
#include <mne/io/bids/bids_path.h>
#include <mne/io/raw_writer.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Options of a recording; fixed at start().
 *
 * @snippet ex_acq_record/main.cpp acq_record_formats
 *
 * @since 3.0.0
 */
struct StreamRecorderOptions
{
    std::size_t bufferSamples = 0;           /**< Samples per block handed to the writer, the unit flushed to disk; 0 = 1 s. */
    std::uint64_t splitBytes = 0;            /**< Size at which the file is split where the format splits (FIFF, at most 2 GiB); 0 for the format's limit. */
    bool directIo = true;                    /**< Bypass the page cache where the format and the file system allow it. */
    bool durable = true;                     /**< Make every block durable before the next one (crash safety). */
    DeviceDescription device;                /**< Source, for the device info of the file, e.g. AcquisitionDevice::description(). */
    ThreadPolicy thread;                     /**< Placement and priority of the recorder's reader thread. */
    std::string datasetName;                 /**< BIDS recordings: Name in a newly created dataset_description.json */
    std::optional<DigPointSet> dig;          /**< Replaces the digitization of the stream's measurement info. */
    std::optional<Transform> devHeadT;       /**< Replaces its device to head transform, e.g. by that of an HPI fit. */
    bool stimChannel = false;                /**< Add the stim channel "STI 101" with the event codes when the stream has none (MNE's convention, FIFFRecorder's default). */
    bool streamEvents = true;                /**< Record the events of the stream; false records only those of addEvent() (a BIDS session that maps the events of another modality). */
    bool closeAtEndOfStream = true;          /**< Complete the file when the stream ends; false keeps it open for annotate() and addEvent() until stop() (RecordingSession). */
    std::optional<RawSampleType> sampleType; /**< Stored type where the format offers a choice; none for the stream's own type where the format stores it as is (FIFF, XDF), else the format's default (BrainVision float32). */
    double resolution = 0.0;                 /**< BrainVision Int16: physical units per bit in SI units; 0 for 0.1 uV. */
};

//=============================================================================================================
/**
 * Progress of a recording; exact once stop() has returned.
 *
 * @snippet ex_acq_record/main.cpp acq_record_formats
 *
 * @since 3.0.0
 */
struct StreamRecorderStats
{
    std::uint64_t firstSample = 0; /**< Stream sample index of the first recorded sample. */
    std::uint64_t samples = 0;     /**< Samples per channel written, including zero-filled lost ones. */
    std::uint64_t lost = 0;        /**< Samples the reader lost or saw overwritten, stored as zeros under BAD_ACQ_SKIP. */
    std::uint64_t events = 0;      /**< Events recorded. */
    std::uint64_t blocks = 0;      /**< Blocks handed to the writer (FIFF data buffers). */
    std::uint64_t bytes = 0;       /**< Bytes written to all files. */
    std::size_t files = 0;         /**< Files started (split parts). */
    bool directIo = false;         /**< Whether the page cache is bypassed. */
};

//=============================================================================================================
/**
 * An event or text annotation of a recording, in samples of the recorded stream.
 *
 * @snippet ex_acq_record/main.cpp acq_record_formats
 *
 * @since 3.0.0
 */
struct RecorderEvent
{
    std::uint64_t sample = 0;   /**< Stream sample index of the onset. */
    std::uint64_t duration = 0; /**< Duration in samples. */
    std::int32_t code = 0;      /**< Event code; 0 for text annotations. */
    std::string description;    /**< Label of the code (StreamInfo::eventLabels), the code, or the annotation's text. */
    bool text = false;          /**< A text annotation of annotate() rather than an event. */
};

ACQ_STD_MEMBERS_BEGIN
//=============================================================================================================
/**
 * Records one stream into a RawWriter on its own threads (reader and writer, double-buffered). Move-only; the
 * destructor equals stop().
 *
 * @snippet ex_acq_record/main.cpp acq_record_formats
 *
 * @since 3.0.0
 */
class ACQIOSHARED_EXPORT StreamRecorder
{
public:
    //=========================================================================================================
    /**
     * Starts recording @p stream to @p path from its next sample, in the format of its extension (make_raw_writer());
     * the header is on disk on return.
     *
     * @param[in] stream    An input or output stream of real, continuous samples in host memory.
     * @param[in] path      The file to create (.fif, .vhdr, .edf, .bdf, .xdf, .snirf).
     * @param[in] options   Buffering, splitting, I/O mode, device description, thread policy.
     *
     * @return The recorder, or UnsupportedFormat (complex or segmented stream, an extension without a writer,
     *         channels the format cannot store), DeviceMemory (the ring is in GPU memory), InvalidParameter
     *         (options that do not fit the format), InvalidState (a stream without a description),
     *         TooManyReaders, or DeviceIo.
     */
    [[nodiscard]] static StreamExpected<StreamRecorder> start(const SampleStream& stream, const std::filesystem::path& path,
                                                              const StreamRecorderOptions& options = {});

    //=========================================================================================================
    /**
     * Starts recording @p stream into @p writer.
     *
     * @param[in] stream    As start(const SampleStream&, const std::filesystem::path&, const StreamRecorderOptions&).
     * @param[in] writer    A writer that has not begun.
     * @param[in] path      The file the writer creates.
     * @param[in] options   As start(const SampleStream&, const std::filesystem::path&, const StreamRecorderOptions&).
     *
     * @return As start(const SampleStream&, const std::filesystem::path&, const StreamRecorderOptions&).
     */
    [[nodiscard]] static StreamExpected<StreamRecorder> start(const SampleStream& stream, std::unique_ptr<RawWriter> writer,
                                                              const std::filesystem::path& path, const StreamRecorderOptions& options = {});

    //=========================================================================================================
    /**
     * Starts recording @p stream into a BIDS dataset; stop() writes the sidecars (channels.tsv, events.tsv, the
     * datatype's JSON, scans.tsv, participants.tsv, dataset_description.json) as mne-bids does. The extension
     * of @p bids chooses the format and with it the datatype: .fif is stored under meg (whatever the channel
     * types, as BIDS stores FIFF), .vhdr, .edf and .bdf under eeg, .snirf under nirs; none means .fif. The
     * recorder numbers split parts itself.
     *
     * @param[in] stream    As start(const SampleStream&, const std::filesystem::path&, const StreamRecorderOptions&).
     * @param[in] bids      Dataset root (created if missing) and entities; subject and task are required.
     * @param[in] options   As start(const SampleStream&, const std::filesystem::path&, const StreamRecorderOptions&);
     *                      StreamRecorderOptions::datasetName names a new dataset.
     *
     * @return As start(const SampleStream&, const std::filesystem::path&, const StreamRecorderOptions&), or
     *         InvalidParameter for a missing root, subject or task, a label that is not alphanumeric, a split
     *         entity, or a format BIDS does not store.
     */
    [[nodiscard]] static StreamExpected<StreamRecorder> start(const SampleStream& stream, const BIDSPath& bids,
                                                              const StreamRecorderOptions& options = {});

    StreamRecorder() noexcept;
    ~StreamRecorder();
    StreamRecorder(StreamRecorder&& other) noexcept;
    StreamRecorder& operator=(StreamRecorder&& other) noexcept;
    StreamRecorder(const StreamRecorder&) = delete;
    StreamRecorder& operator=(const StreamRecorder&) = delete;

    /** @return true from start() until stop(), or until the stream ended and everything is on disk. */
    [[nodiscard]] bool isRecording() const noexcept;

    /** @return Whether the reader has drained the stream, even when the file awaits stop(). @since 3.0.0 */
    [[nodiscard]] bool inputEnded() const;

    //=========================================================================================================
    /**
     * Records every sample committed until now, writes the annotations and closes the files (and writes the
     * BIDS sidecars). Idempotent.
     *
     * @return The first error of the recording (DeviceIo), or success.
     */
    StreamError stop();

    /**
     * Switches between recording input and writing zeros marked BAD_ACQ_SKIP at the committed stream position.
     * Stream events remain on their original sample axis. Pauses do not count as overruns.
     *
     * @param[in] paused   True to pause, false to resume.
     * @return First sample affected, or InvalidState if not recording or already in that state.
     * @since 3.0.0
     */
    [[nodiscard]] StreamExpected<std::uint64_t> setPaused(bool paused);

    //=========================================================================================================
    /**
     * Adds a text annotation, e.g. a marker or a change an operator or agent made, written into the file with the
     * next block, or when the recording stops (and into events.tsv of a BIDS recording). Thread-safe.
     *
     * @param[in] sample        Stream sample index of the onset; one before the first recorded sample counts as
     *                          the first.
     * @param[in] duration      Duration in samples; 0 for an instant.
     * @param[in] description   The annotation's text.
     *
     * @return Success, or InvalidState (not recording, or the annotations are written already).
     */
    StreamError annotate(std::uint64_t sample, std::uint64_t duration, std::string description);

    //=========================================================================================================
    /**
     * Adds an event that the stream does not carry itself, e.g. one of another modality of a BIDS session mapped
     * onto this stream's samples; recorded as an annotation (not into the stim channel). Thread-safe.
     *
     * @param[in] event   Stream sample index, duration in samples, and code (labelled by StreamInfo::eventLabels).
     *
     * @return Success, or InvalidState (not recording, or the annotations are written already).
     */
    StreamError addEvent(const StreamEvent& event);

    /** @return Progress counters. */
    [[nodiscard]] StreamRecorderStats stats() const noexcept;

    /** @return The files written so far, in split order. */
    [[nodiscard]] std::vector<std::filesystem::path> files() const;

    /** @return The measurement info the file was begun with (channels, calibrations, meas_date); empty before start(). */
    [[nodiscard]] Info info() const;

    /** @return The events and text annotations recorded so far; complete once stop() has returned. */
    [[nodiscard]] std::vector<RecorderEvent> events() const;

    /** @return Stream samples removed when rebasing a start beyond int32, otherwise zero. A replay's original offset is added separately. */
    [[nodiscard]] std::uint64_t origin() const noexcept;

    /** @return What the file keeps; see RawWriter::capabilities(). */
    [[nodiscard]] RawWriterCapabilities capabilities() const;

private:
    struct Impl;
    explicit StreamRecorder(std::unique_ptr<Impl> impl) noexcept;

    std::unique_ptr<Impl> m_pImpl;
};
ACQ_STD_MEMBERS_END

} // namespace mne

#endif // ACQ_FIFF_STREAM_RECORDER_H
