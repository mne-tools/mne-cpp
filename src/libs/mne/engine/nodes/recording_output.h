//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     recording_output.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    RecordingOutput: a sink that records its input to FIFF while the graph runs (D39, writetofile of 2.x).
 *
 * The node copies every block of its input, in physical units, into a stream ring of its own; a FIFFRecorder of
 * mne_acq_fiff reads that ring on its own threads and writes the FIFF file (split into parts at the split size), so
 * the graph never waits for the disk. The node writes into the ring from the first block on; a recording starts
 * with the next sample, its FIFF first sample includes any original replay offset, and stopping writes everything
 * committed until then.
 *
 * Pause and resume: the recorder replaces paused samples with zeros under BAD_ACQ_SKIP. Pause and resumption
 * are annotated at their respective boundaries without shortening the timeline. Text
 * annotations (markers, every change a client made, D40) are written into the file with the sample of the input they
 * refer to (annotate()). If the disk falls behind by more than the ring holds, the recorder stores the lost samples
 * as zeros under BAD_ACQ_SKIP annotations, so the file's sample axis stays that of the input.
 */

#ifndef ENGINE_RECORDING_OUTPUT_H
#define ENGINE_RECORDING_OUTPUT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/json.h>
#include <mne/core/dig_point_set.h>
#include <mne/core/transform.h>
#include <mne/engine/engine_error.h>
#include <mne/engine/engine_global.h>
#include <mne/engine/node.h>
#include <mne/engine/node_parameter.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class BIDSPath;
class SampleStream;
struct RecordingSessionOptions;

//=============================================================================================================
/**
 * What a RecordingOutput does now.
 *
 * @since 3.0.0
 */
enum class RecordingOutputState : std::uint8_t
{
    Idle,      /**< Not recording. */
    Recording, /**< Writing the input to the file. */
    Paused     /**< A recording is open; the input is not written. */
};

//=============================================================================================================
/**
 * @param[in] state   A recording state.
 *
 * @return "idle", "recording" or "paused".
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::string_view to_string(RecordingOutputState state) noexcept;

//=============================================================================================================
/**
 * @brief Progress of a recording: state, files, samples, elapsed time and free disk space.
 *
 * @snippet ex_engine_live/main.cpp engine_live_recording
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT RecordingStatus
{
    RecordingOutputState state = RecordingOutputState::Idle; /**< What the node does now. */
    std::string file{};                                      /**< The file of the current or last recording. */
    std::vector<std::string> files{};                        /**< Its parts, in split order. */
    std::uint64_t first_sample = 0;                          /**< Stream index of its first sample, excluding the original replay offset. */
    std::uint64_t samples = 0;                               /**< Samples per channel on disk. */
    std::uint64_t lost = 0;                                  /**< Samples the recorder lost (zeros under BAD_ACQ_SKIP). */
    std::uint64_t bytes = 0;                                 /**< Bytes written. */
    std::uint64_t annotations = 0;                           /**< Text annotations added. */
    bool session = false;                                    /**< True for a continuous device-level BIDS recording. @since 3.0.0 */
    double elapsed = 0.0;                                    /**< Seconds recorded, without pauses. */
    std::uint64_t free_bytes = 0;                            /**< Free space on the disk of the file; 0 if unknown. */
    std::string error{};                                     /**< The recorder's first error; empty if none. */

    /** @return The status as JSON, with the state as text and the elapsed time and free space in seconds and bytes. */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @brief What a recording writes into its measurement info instead of the input's: the digitization of the head and
 * the head position in the MEG device (D59), e.g. those of MNE Scan's Digitize step and of an HPI fit.
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT RecordingHeadInfo
{
    std::optional<DigPointSet> dig;      /**< Fiducials, HPI coils, EEG electrodes and head shape points in head coordinates; none keeps the input's. */
    std::optional<Transform> dev_head_t; /**< The device to head transform; none keeps the input's. */
};

//=============================================================================================================
/**
 * A sink that records its input to FIFF (D39). Recording is controlled on the control path, thread-safe:
 * start(), pause(), resume(), stop(), or the live parameter "recording". process() only copies the block into a
 * ring and never waits; it allocates nothing.
 *
 * @brief Sink that records its input to a FIFF file through FIFFRecorder, with pause, split size and annotations.
 *
 * @snippet ex_engine_live/main.cpp engine_live_recording
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT RecordingOutput : public Node
{
public:
    /** Sample of annotate() meaning the newest sample the node has taken. */
    static constexpr std::uint64_t kLatest = std::numeric_limits<std::uint64_t>::max();

    /** @brief File, split size, whether it records from the start, and the length of its ring. */
    struct Settings
    {
        std::string file{};         /**< FIFF file, e.g. "/data/sub-01_raw.fif"; further parts are created next to it. */
        double split_size = 2048.0; /**< Size at which the file is split, in MiB (at most 2048: FIFF positions are 32 bit). */
        bool recording = false;     /**< Starts recording with the first block. */
        double ring_seconds = 10.0; /**< How far the disk may fall behind before samples are lost, in seconds. */
    };

    //=========================================================================================================
    /**
     * @param[in] settings   File, split size, whether it records from the start, ring length.
     */
    explicit RecordingOutput(Settings settings);

    /** Stops a recording. */
    ~RecordingOutput() override;

    RecordingOutput(const RecordingOutput&) = delete;
    RecordingOutput& operator=(const RecordingOutput&) = delete;
    RecordingOutput(RecordingOutput&&) = delete;
    RecordingOutput& operator=(RecordingOutput&&) = delete;

    /** @return Type "recording_output", input "in", no output, allocation-free, no output to a person. */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * Creates the ring for the input's channels (the measurement info of the input, or channels "CH 001", ... of
     * unknown kind) and, if Settings::recording, starts recording.
     *
     * @param[in] inputs        One signal.
     * @param[in] max_samples   Most samples per block.
     *
     * @return No outputs, or ShapeMismatch (not one input), InvalidParameter (no sampling rate) or Failed (the ring
     *         or the recording cannot be created).
     */
    [[nodiscard]] EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) override;

    //=========================================================================================================
    /**
     * Copies the block into the ring; never waits. The recorder masks pauses on the writer thread.
     *
     * @param[in] inputs    One block.
     * @param[in] outputs   None.
     *
     * @return Nothing, or NotPrepared.
     */
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override;

    /** Keeps the ring and the recording; a new stream continues the file. */
    void reset() noexcept override;

    //=========================================================================================================
    /**
     * Starts recording with the next sample; control path.
     *
     * @param[in] file   The FIFF file; empty for Settings::file.
     * @param[in] head   What the file's measurement info holds instead of the input's digitization and head position
     *                   (@since 3.0.0); empty for the input's.
     *
     * @return Nothing, or NotPrepared (before prepare()), Busy (it records already), InvalidParameter (no file) or
     *         Failed (the recorder's error).
     */
    EngineExpected<void> start(std::string file = {}, RecordingHeadInfo head = {});

    /**
     * Records the device inputs directly as one BIDS session rather than the graph's single-rate signal.
     * Pausing would break their clock relationship and is refused. The event stream supplies the sample count;
     * bytes and lost samples are summed over all modalities.
     *
     * @param[in] streams  The source device's input streams, in recording order.
     * @param[in] bids     The dataset and recording entities.
     * @param[in] options  Modality formats, devices and event stream.
     * @return Nothing, or Busy (already recording) or Failed (the recorder's error).
     * @since 3.0.0
     */
    EngineExpected<void> start_session(std::span<const SampleStream> streams, const BIDSPath& bids, const RecordingSessionOptions& options);

    /** @return Nothing, or InvalidParameter (not recording or a continuous BIDS session). Starts a BAD_ACQ_SKIP interval. */
    EngineExpected<void> pause();

    /** @return Nothing, or InvalidParameter (it is not paused). Writes again from the next block. */
    EngineExpected<void> resume();

    //=========================================================================================================
    /**
     * Writes everything recorded until now, the annotations, and closes the files; control path.
     *
     * @return The status of the finished recording, or InvalidParameter (it does not record) or Failed (the
     *         recorder's error; the files hold what was written).
     */
    EngineExpected<RecordingStatus> stop();

    //=========================================================================================================
    /**
     * Adds a text annotation to the recording; control path, thread-safe.
     *
     * @param[in] text       Its text, e.g. "marker 1" or "agent set pipeline/filter/h_freq = 30".
     * @param[in] sample     Sample index of the input (BlockView::first_sample()) it refers to; kLatest for the newest
     *                       sample taken. A sample in a pause keeps its position inside the skipped interval.
     * @param[in] duration   Duration in samples; 0 for an instant.
     *
     * @return Nothing, or InvalidParameter (it does not record) or Failed.
     */
    EngineExpected<void> annotate(std::string text, std::uint64_t sample = kLatest, std::uint64_t duration = 0);

    /** @return The state, files and progress; control path. */
    [[nodiscard]] RecordingStatus status() const;

    /** @return The settings it was created with, and the file, split size and recording changed since. */
    [[nodiscard]] Settings settings() const;

    //=========================================================================================================
    /**
     * @return The live parameters file, split_size and recording, all immediate; the descriptions NodeRegistry gives
     *         for "recording_output".
     */
    [[nodiscard]] static std::vector<NodeParameterInfo> parameter_infos();

    /** @return parameter_infos(). */
    [[nodiscard]] std::vector<NodeParameterInfo> parameters() const override;

    //=========================================================================================================
    /**
     * @param[in] id   "file", "split_size" or "recording".
     *
     * @return Its value, or InvalidParameter.
     */
    [[nodiscard]] EngineExpected<NodeParameterValue> parameter(std::string_view id) const override;

    //=========================================================================================================
    /**
     * Applies a parameter on the control path: "recording" starts or stops the recording at once, "file" and
     * "split_size" apply to the next recording. Nothing is posted to the real-time thread.
     *
     * @param[in] id      "file", "split_size" or "recording".
     * @param[in] value   The new value.
     *
     * @return No change for the mailbox, or InvalidParameter or the error of start() / stop().
     */
    [[nodiscard]] EngineExpected<std::unique_ptr<ParameterChange>> stage_parameter(std::string_view id, const NodeParameterValue& value) override;

    /** @return One result, "status" (ResultKind::Other). */
    [[nodiscard]] std::vector<PublishedResultInfo> published_results() const override;

    //=========================================================================================================
    /**
     * @param[in] name   "status".
     *
     * @return status() as JSON, or InvalidParameter.
     */
    [[nodiscard]] EngineExpected<JSONObject> result_summary(std::string_view name) const override;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace mne

#endif // ENGINE_RECORDING_OUTPUT_H
