//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     stream_source.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    StreamSource: brings the samples of an mne_acq stream (a device, an LSL outlet, a fiff:// replay) into a graph.
 */

#ifndef ENGINE_STREAM_SOURCE_H
#define ENGINE_STREAM_SOURCE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/engine/engine_global.h>
#include <mne/engine/node.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <string_view>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class SampleStream;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Reads one input stream of mne_acq losslessly and delivers it in blocks of the graph's block length, decoded from
 * the device's native format into physical units (D1). acquire() waits until a full block is committed (at the end
 * of a stream: the rest), so the blocks do not depend on how the device commits. A fiff:// replay delivers the
 * values of Raw::read_raw_segment bit for bit, so a graph fed by a replay computes what the same graph fed by a
 * RecordingSource of the file computes, in real time (realtime=1) or as fast as possible (realtime=0, with a gating
 * reader). A k-space stream with MR readout headers (mne_acq's MRReadoutDecoder, e.g. blochsim://) has no measurement
 * info; its rows are the real and imaginary part of every coil followed by the trajectory of every sample (declared
 * and measured k in cycles per field of view, readout, index in the readout, readout length, flags), the input of
 * MRIReconstructionStream. Other complex streams are refused in prepare().
 *
 * @brief Source node of an mne_acq stream: lossless reader, native samples decoded into physical blocks.
 *
 * @snippet ex_engine/main.cpp engine_run
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT StreamSource : public SourceNode
{
public:
    /** @brief How the stream is read. */
    struct Settings
    {
        bool gating = false;      /**< The device waits for this reader instead of overwriting (a replay or conversion; a live device cannot wait). */
        bool low_latency = false; /**< Wake by busy-polling for the shortest latency; occupies a core. */
    };

    //=========================================================================================================
    /**
     * Reads a stream whose device the caller owns and starts, losslessly and without gating.
     *
     * @param[in] stream   The stream; the reader attaches in prepare().
     * @param[in] info     Measurement info of the channels; null to convert the stream's metadata (mne_acq_fiff).
     */
    explicit StreamSource(const SampleStream& stream, std::shared_ptr<const Info> info = nullptr);

    //=========================================================================================================
    /**
     * Reads a stream whose device the caller owns and starts.
     *
     * @param[in] stream     The stream; the reader attaches in prepare().
     * @param[in] info       Measurement info of the channels; null to convert the stream's metadata (mne_acq_fiff).
     * @param[in] settings   Gating and wake-up.
     */
    StreamSource(const SampleStream& stream, std::shared_ptr<const Info> info, Settings settings);

    //=========================================================================================================
    /**
     * Opens a device by URI and reads its first stream; the device starts with the first acquire() and closes with
     * the source. Registers the fiff:// scheme; other schemes are registered by the caller.
     *
     * @param[in] uri        Device URI, e.g. "fiff:///data/sample_audvis_raw.fif?realtime=0".
     * @param[in] settings   Gating and wake-up.
     *
     * @return The source, or Source with the device's error.
     */
    [[nodiscard]] static EngineExpected<std::shared_ptr<StreamSource>> open(std::string_view uri, Settings settings);

    /** @param[in] uri   Device URI. @return The source without gating, or Source with the device's error. */
    [[nodiscard]] static EngineExpected<std::shared_ptr<StreamSource>> open(std::string_view uri);

    ~StreamSource() override;
    StreamSource(const StreamSource&) = delete;
    StreamSource& operator=(const StreamSource&) = delete;

    /** @return Type "stream_source", no input, output "out", allocation-free. */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * Attaches the reader and allocates nothing else; once prepared, preparing again keeps the reader.
     *
     * @param[in] inputs        None.
     * @param[in] max_samples   Samples per block.
     *
     * @return The stream's signal, or Source (no reader), ShapeMismatch (inputs given).
     */
    [[nodiscard]] EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) override;

    //=========================================================================================================
    /**
     * Waits until a block of the prepared length is committed, or the rest at the end of the stream.
     *
     * @param[in] timeout   Longest wait.
     *
     * @return Nothing, or Timeout, EndOfStream, NotPrepared or Source.
     */
    BlockResult acquire(std::chrono::nanoseconds timeout) noexcept override;

    //=========================================================================================================
    /**
     * Waits until the next @p count samples are committed, or the rest at the end of the stream. This is how the
     * stream follows the reference source of a graph with several sources.
     *
     * @param[in] count     Samples to wait for, at most the prepared block length.
     * @param[in] timeout   Longest wait.
     *
     * @return Nothing, or Timeout, EndOfStream, NotPrepared, InvalidParameter or Source.
     *
     * @since 3.0.0
     */
    BlockResult acquire_samples(Eigen::Index count, std::chrono::nanoseconds timeout) noexcept override;

    //=========================================================================================================
    /**
     * Decodes the acquired block into the output and releases it to the ring.
     *
     * @param[in] inputs    None.
     * @param[in] outputs   One block.
     *
     * @return Nothing, NotPrepared (no block acquired) or SamplesLost (the device overwrote the block while it was decoded).
     */
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override;

    /** Keeps the position in the stream: a stream cannot be rewound. */
    void reset() noexcept override;

    /** @return Samples of the acquired block. */
    [[nodiscard]] Eigen::Index acquired_samples() const noexcept MNE_NONBLOCKING override;

    /** @return Its first sample, counted from the first sample the stream delivered. */
    [[nodiscard]] std::uint64_t acquired_first_sample() const noexcept MNE_NONBLOCKING override;

    /** @return Samples the reader lost to overrun. */
    [[nodiscard]] std::uint64_t lost_samples() const noexcept override;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace mne

#endif // ENGINE_STREAM_SOURCE_H
