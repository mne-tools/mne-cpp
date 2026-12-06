//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     stream_output.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    StreamOutput: the base of the sink nodes that write into an mne_acq output stream.
 */

#ifndef ENGINE_STREAM_OUTPUT_H
#define ENGINE_STREAM_OUTPUT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/engine/engine_global.h>
#include <mne/engine/node.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <cstdint>
#include <memory>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class AcquisitionDevice;
class SampleStream;
struct StreamInfo;
} // namespace mne

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief What every sink into an output stream has: a margin of silence and the declared hold on underrun.
 *
 * @snippet ex_engine_audio_output/main.cpp engine_signal_output
 *
 * @since 3.0.0
 */
struct StreamOutputSettings
{
    Eigen::Index lead_samples = 0; /**< Silence before the first block and after a gap (SignalOutput), or the delay of a pulse after the earliest sample the device still takes (TriggerOutput): the margin against the graph's jitter. */
    bool hold_on_underrun = false; /**< Declares, in prepare(), that the device may hold the last value on underrun (StreamInfo::holdLastDeclared); set it like the node's NodePolicy::output.hold_on_underrun, which the engine does not pass to a node. */
};

//=============================================================================================================
/**
 * A sink that writes into an output stream of mne_acq (audio, analog or trigger output; OutputCapture records what
 * the device emitted). Its process() never waits: a block the stream has no space for is dropped and counted, and
 * where the graph delivers too late the device plays the stream's underrun fill (zero for outputs that reach a
 * person) and the node counts the gap. Output to a person is never late; it is dropped.
 *
 * Writer: the first prepare() takes the stream's writer. Nodes of this family that write the same stream share it,
 * so a graph swap may replace the node by a new one for the same stream: the new node prepares while the old one
 * still runs, and the stream goes on. The stream ends (StreamWriter::finish()) when the last node that writes it is
 * destroyed. Two such nodes in one graph would interleave their blocks in the stream; a graph has one.
 *
 * A node created by URI owns its device (own_device()), starts it in prepare() and closes it with the node.
 *
 * @brief Base of the sink nodes that write into an mne_acq output stream: never waits, shares the writer.
 *
 * @snippet ex_engine_audio_output/main.cpp engine_signal_output
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT StreamOutput : public Node
{
public:
    ~StreamOutput() override;
    StreamOutput(const StreamOutput&) = delete;
    StreamOutput& operator=(const StreamOutput&) = delete;
    StreamOutput(StreamOutput&&) = delete;
    StreamOutput& operator=(StreamOutput&&) = delete;

    /** @return The output stream. */
    [[nodiscard]] SampleStream stream() const;

    /** @return The margin and the declared hold. */
    [[nodiscard]] const StreamOutputSettings& output_settings() const noexcept;

    /** @return Samples written into the stream, silence of the margin excluded; thread-safe. */
    [[nodiscard]] std::uint64_t written_samples() const noexcept;

    /** @return Samples dropped because the stream had no space or the device had passed them; thread-safe. */
    [[nodiscard]] std::uint64_t dropped_samples() const noexcept;

    /** @return Samples the device played as underrun fill before a block of the node arrived; thread-safe. */
    [[nodiscard]] std::uint64_t underrun_samples() const noexcept;

    //=========================================================================================================
    /**
     * Lets the node own the device of its stream: prepare() starts it, the node closes it when destroyed. For nodes
     * created by URI, e.g. by the NodeRegistry.
     *
     * @param[in] device   The opened device the stream belongs to.
     */
    void own_device(std::unique_ptr<AcquisitionDevice> device);

protected:
    //=========================================================================================================
    /**
     * @param[in] output     An output stream.
     * @param[in] settings   Margin and declared hold.
     */
    StreamOutput(const SampleStream& output, StreamOutputSettings settings);

    //=========================================================================================================
    /**
     * The prepare step of the family: takes or shares the stream's writer, declares the hold on underrun, allocates
     * the silence of the margin and starts an owned device.
     *
     * @return The description of the stream, or Source (no output stream, its writer is taken by another writer,
     *         the device does not start), InvalidParameter (a negative margin, a hold the stream rejects).
     */
    [[nodiscard]] EngineExpected<std::shared_ptr<const StreamInfo>> prepare_output();

    //=========================================================================================================
    /**
     * Appends samples to the stream, after the margin of silence when the last block followed a start or a gap;
     * never waits, allocates nothing.
     *
     * @param[in] data      Element (0, 0), column-major: the channels of one sample after each other.
     * @param[in] samples   Samples; the stream's channels per sample.
     *
     * @return Whether the samples were written; otherwise they were dropped and counted.
     */
    bool append_samples(const double* data, std::size_t samples) noexcept MNE_NONBLOCKING;

    //=========================================================================================================
    /**
     * Writes samples at the earliest sample the device still takes plus the margin, with an event at its start;
     * the samples before are the stream's fill. Never waits, allocates nothing.
     *
     * @param[in] data         Element (0, 0), column-major as for append_samples().
     * @param[in] samples      Samples.
     * @param[in] event_code   Code of the event written with them.
     *
     * @return Whether the samples were written; otherwise they were dropped and counted.
     */
    bool schedule_samples(const double* data, std::size_t samples, std::int32_t event_code) noexcept MNE_NONBLOCKING;

    //=========================================================================================================
    /**
     * Writes @p state as the value of every sample from the write position up to the earliest sample the device
     * still takes plus the margin, for outputs that carry a state rather than a signal (a sequence parameter, a head
     * pose): the device reads the newest state at its next sample, and the state written for samples further ahead is
     * not repeated. Samples the device passed before the write position are the stream's underrun fill. Never waits,
     * allocates nothing.
     *
     * @param[in] state   One sample: the stream's channels.
     *
     * @return Whether the state was written or already queued up to the margin; false if it was dropped and counted.
     *
     * @since 3.0.0
     */
    bool write_state(const double* state) noexcept MNE_NONBLOCKING;

    /** The next block starts after the margin again, as after a start; allocates nothing. */
    void restart_output() noexcept;

    /** @return Whether prepare_output() took the writer. */
    [[nodiscard]] bool output_prepared() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_output;
};

} // namespace mne

#endif // ENGINE_STREAM_OUTPUT_H
