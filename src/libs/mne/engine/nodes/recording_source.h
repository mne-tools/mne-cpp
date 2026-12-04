//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     recording_source.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    RecordingSource: brings a recording (a raw file or data in memory) into a graph, as fast as it is read.
 */

#ifndef ENGINE_RECORDING_SOURCE_H
#define ENGINE_RECORDING_SOURCE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/engine/engine_global.h>
#include <mne/engine/node.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <memory>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class Raw;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Delivers a recording in blocks of the graph's block length, starting at its first sample (index 0), the way a
 * fiff:// replay of the same file starts. acquire() reads the next block with Raw::read_raw_segment (a file) or
 * takes it from memory, so a graph runs offline as fast as its nodes compute; process() only copies.
 *
 * @brief Source node of a recording: a raw file read block by block, or data in memory, for offline runs.
 *
 * @snippet ex_engine/main.cpp engine_graph
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT RecordingSource : public SourceNode
{
public:
    //=========================================================================================================
    /**
     * @param[in] raw   An opened raw recording, e.g. from read_raw_fif().
     */
    explicit RecordingSource(Raw raw);

    //=========================================================================================================
    /**
     * @param[in] data   Channels by samples in physical units.
     * @param[in] info   Measurement info of the channels, or null; its sfreq is the sampling rate.
     * @param[in] sfreq  Sampling rate in Hz where @p info is null.
     */
    RecordingSource(Eigen::MatrixXd data, std::shared_ptr<const Info> info, double sfreq = 0.0);

    //=========================================================================================================
    /**
     * Opens a raw FIFF file.
     *
     * @param[in] path   The file.
     *
     * @return The source, or Source with the reader's error.
     */
    [[nodiscard]] static EngineExpected<std::shared_ptr<RecordingSource>> open(const std::filesystem::path& path);

    ~RecordingSource() override;

    /** @return Type "recording_source", no input, output "out", allocation-free. */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * Allocates the block read ahead.
     *
     * @param[in] inputs        None.
     * @param[in] max_samples   Samples per block.
     *
     * @return The recording's signal, or ShapeMismatch (inputs given), Source (no sampling rate).
     */
    [[nodiscard]] EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) override;

    //=========================================================================================================
    /**
     * Reads the next block; never waits.
     *
     * @param[in] timeout   Unused.
     *
     * @return Nothing, or EndOfStream after the last sample, NotPrepared or Source (a read failed).
     */
    BlockResult acquire(std::chrono::nanoseconds timeout) noexcept override;

    //=========================================================================================================
    /**
     * Reads the next @p count samples; never waits. This is how the recording follows the reference source of a
     * graph with several sources.
     *
     * @param[in] count     Samples to read, at most the prepared block length.
     * @param[in] timeout   Unused.
     *
     * @return Nothing, or EndOfStream after the last sample, NotPrepared, InvalidParameter or Source.
     *
     * @since 3.0.0
     */
    BlockResult acquire_samples(Eigen::Index count, std::chrono::nanoseconds timeout) noexcept override;

    //=========================================================================================================
    /**
     * Copies the block read by acquire() to the output.
     *
     * @param[in] inputs    None.
     * @param[in] outputs   One block.
     *
     * @return Nothing, or NotPrepared.
     */
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override;

    /** Rewinds to the first sample. */
    void reset() noexcept override;

    /** @return Samples of the acquired block. */
    [[nodiscard]] Eigen::Index acquired_samples() const noexcept MNE_NONBLOCKING override;

    /** @return Its first sample, 0 for the first sample of the recording. */
    [[nodiscard]] std::uint64_t acquired_first_sample() const noexcept MNE_NONBLOCKING override;

    /** @return Samples per channel of the recording. */
    [[nodiscard]] Eigen::Index samples() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace mne

#endif // ENGINE_RECORDING_SOURCE_H
