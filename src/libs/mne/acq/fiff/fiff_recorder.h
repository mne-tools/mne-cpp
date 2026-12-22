//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_recorder.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    FIFFRecorder: records any stream to FIFF (optionally as BIDS) while it is acquired.
 *
 * A FIFFRecorder is a StreamRecorder (stream_recorder.h) with the FIFF writer of mne_io (FIFFRawWriter), durable
 * blocks and the stim channel STI 101; StreamRecorder records the same streams to the other formats. The recorder consumes the stream through its own Lossless reader, so it never slows the producer; if the
 * disk cannot keep up, the reader loses samples instead and the recorder writes them as zeros under a
 * BAD_ACQ_SKIP annotation, which keeps the file's sample axis that of the stream.
 *
 * Samples keep their native format: int16 is stored as FIFFT_DAU_PACK16, packed int24 and int32 as FIFFT_INT,
 * float32 as FIFFT_FLOAT and float64 as FIFFT_DOUBLE, each bit-exact. FIFF has one calibration per channel
 * and no offset, so mne.io.read_raw_fif returns raw * float32(scale * 10^unitExponent) for every channel;
 * a stream with a non-zero offset or digital bits in its words is stored as float64 physical values
 * (raw * scale + offset) with that power of ten as calibration instead. The calibration is that of the
 * stream's metadata when recording starts.
 *
 * Events become annotations (label from StreamInfo::eventLabels, or the code) and, when the stream has
 * no stim channel of its own, the extra stim channel "STI 101" carrying each code for the event's duration.
 * The measurement date is the UTC time of stream sample 0 from the stream's clock model; the device and
 * the clock provenance (clock domain, timebase and lock state, clock source) go into the device info and
 * the description of the measurement info.
 *
 * File layout: every FIFF data buffer is one block of whole 4 KiB pages, written with aligned direct I/O
 * and flushed before the previous block's end marker is turned into a link to it. A file cut off by a crash
 * or power loss therefore ends at the last complete buffer and reads without warnings. Files are split
 * at FIFFRecorderOptions::splitBytes into linked parts named like those of MNE-Python (raw.fif,
 * raw-1.fif, ...; split-01, split-02 for BIDS); annotations are written into the first part on stop().
 *
 * @code
 * auto device = mne::AcquisitionDevice::open("synthetic://?eeg=32&sfreq=1000");
 * mne::FIFFRecorderOptions options;
 * options.device = device->description();
 * auto recorder = mne::FIFFRecorder::start(device->stream(), "/data/session_raw.fif", options);
 * device->start();
 * // ... acquire ...
 * device->stop();
 * recorder->stop(); // everything committed until now is on disk; mne.io.read_raw_fif reads it
 * @endcode
 */

#ifndef ACQ_FIFF_RECORDER_H
#define ACQ_FIFF_RECORDER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acq_fiff_global.h"
#include "../device_backend.h"
#include "../stream_error.h"
#include "../sample_stream.h"
#include "../thread_policy.h"
#include <mne/core/dig_point_set.h>
#include <mne/core/transform.h>
#include <mne/io/bids/bids_path.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <cstdint>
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
 * @snippet ex_acq_record/main.cpp acq_record_fiff
 */
struct FIFFRecorderOptions
{
    std::size_t bufferSamples = 0;         /**< Samples per FIFF data buffer, the unit flushed to disk; 0 = 1 s. */
    std::uint64_t splitBytes = 2147483648; /**< Size at which the file is split, at most 2 GiB (FIFF positions are int32). */
    bool directIo = true;                  /**< Bypass the page cache where the file system allows it. */
    DeviceDescription device;              /**< Source, for the device info of the file, e.g. AcquisitionDevice::description(). */
    ThreadPolicy thread;                   /**< Placement and priority of the recorder's reader thread. */
    std::string datasetName;               /**< BIDS recordings: Name in a newly created dataset_description.json */
    std::optional<DigPointSet> dig;        /**< Replaces the digitization of the stream's measurement info: fiducials, HPI coils, EEG electrodes and head shape in head coordinates, e.g. those of MNE Scan's Digitize step. @since 3.0.0 */
    std::optional<Transform> devHeadT;     /**< Replaces its device to head transform, e.g. by that of an HPI fit. @since 3.0.0 */
};

//=============================================================================================================
/**
 * Progress of a recording; exact once stop() has returned.
 *
 * @snippet ex_acq_record/main.cpp acq_record_fiff
 */
struct FIFFRecorderStats
{
    std::uint64_t firstSample = 0; /**< Stream index of the first recorded sample, excluding the original replay offset. */
    std::uint64_t samples = 0;     /**< Samples per channel flushed to disk, including zero-filled lost ones. */
    std::uint64_t lost = 0;        /**< Samples the reader lost or saw overwritten, stored as zeros under BAD_ACQ_SKIP. */
    std::uint64_t events = 0;      /**< Events recorded. */
    std::uint64_t buffers = 0;     /**< FIFF data buffers flushed to disk. */
    std::uint64_t bytes = 0;       /**< Bytes written to all files. */
    std::size_t files = 0;         /**< Files started (split parts). */
    bool directIo = false;         /**< Whether the page cache is bypassed. */
};

ACQ_STD_MEMBERS_BEGIN
//=============================================================================================================
/**
 * Records one stream to FIFF on its own threads (reader and writer, double-buffered). Move-only; the
 * destructor equals stop().
 *
 * @snippet ex_acq_record/main.cpp acq_record_fiff
 * @snippet ex_acq_record/main.cpp acq_record_bids
 */
class ACQIOSHARED_EXPORT FIFFRecorder
{
public:
    //=========================================================================================================
    /**
     * Starts recording @p stream to @p path from its next sample; the measurement info is on disk on return.
     *
     * @param[in] stream    An input or output stream of real, continuous samples in host memory.
     * @param[in] path      FIFF file to create; further split parts are created next to it.
     * @param[in] options   Buffering, splitting, I/O mode, device description, thread policy.
     *
     * @return The recorder, or UnsupportedFormat (complex or segmented stream), DeviceMemory (the ring is in
     *         GPU memory), InvalidParameter (splitBytes out of range), InvalidState (a stream without a
     *         description), TooManyReaders, or DeviceIo.
     */
    [[nodiscard]] static StreamExpected<FIFFRecorder> start(const SampleStream& stream, const std::string& path,
                                                            const FIFFRecorderOptions& options = {});

    //=========================================================================================================
    /**
     * Starts recording @p stream into a BIDS dataset; stop() writes the sidecars (channels.tsv, events.tsv,
     * meg.json, dataset_description.json) as mne-bids does. BIDS stores FIFF under the meg datatype, whatever
     * the channel types: the file is root/sub-&lt;subject&gt;[/ses-&lt;session&gt;]/meg/..._meg.fif, so the
     * datatype, suffix and extension of @p bids are replaced, and the recorder numbers split parts itself.
     *
     * @param[in] stream    As start(const SampleStream&, const std::string&, const FIFFRecorderOptions&).
     * @param[in] bids      Dataset root (created if missing) and entities; subject and task are required.
     * @param[in] options   As start(const SampleStream&, const std::string&, const FIFFRecorderOptions&);
     *                      FIFFRecorderOptions::datasetName names a new dataset.
     *
     * @return As start(const SampleStream&, const std::string&, const FIFFRecorderOptions&), or InvalidParameter
     *         for a missing root, subject or task, a label that is not alphanumeric, or a split entity.
     */
    [[nodiscard]] static StreamExpected<FIFFRecorder> start(const SampleStream& stream, const BIDSPath& bids,
                                                            const FIFFRecorderOptions& options = {});

    FIFFRecorder() noexcept;
    ~FIFFRecorder();
    FIFFRecorder(FIFFRecorder&& other) noexcept;
    FIFFRecorder& operator=(FIFFRecorder&& other) noexcept;
    FIFFRecorder(const FIFFRecorder&) = delete;
    FIFFRecorder& operator=(const FIFFRecorder&) = delete;

    /** @return true from start() until stop(), or until the stream ended and everything is on disk. */
    [[nodiscard]] bool isRecording() const noexcept;

    //=========================================================================================================
    /**
     * Records every sample committed until now, writes the annotations and closes the files (and writes
     * the BIDS sidecars). Idempotent.
     *
     * @return The first error of the recording (DeviceIo), or success.
     */
    StreamError stop();

    /**
     * @param[in] paused   True to write zeros under BAD_ACQ_SKIP, false to record samples again.
     * @return First stream sample affected, or InvalidState if not recording or already in that state.
     * @since 3.0.0
     */
    [[nodiscard]] StreamExpected<std::uint64_t> setPaused(bool paused);

    //=========================================================================================================
    /**
     * Adds a text annotation, e.g. a marker or a change an operator or agent made, written into the file with the
     * events when the recording stops (and into events.tsv of a BIDS recording). Thread-safe.
     *
     * @param[in] sample        Stream sample index of the onset; one before the first recorded sample counts as
     *                          the first.
     * @param[in] duration      Duration in samples; 0 for an instant.
     * @param[in] description   The annotation's text.
     *
     * @return Success, or InvalidState (not recording, or the annotations are written already).
     *
     * @since 3.0.0
     */
    StreamError annotate(std::uint64_t sample, std::uint64_t duration, std::string description);

    /** @return Progress counters. */
    [[nodiscard]] FIFFRecorderStats stats() const noexcept;

    /** @return The files written so far, in split order. */
    [[nodiscard]] std::vector<std::string> files() const;

private:
    struct Impl;
    explicit FIFFRecorder(std::unique_ptr<Impl> impl) noexcept;

    std::unique_ptr<Impl> m_pImpl;
};
ACQ_STD_MEMBERS_END

} // namespace mne

#endif // ACQ_FIFF_RECORDER_H
