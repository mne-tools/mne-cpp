//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     filter_stream.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    FilterStream: causal Butterworth filtering of a stream, block by block.
 */

#ifndef ENGINE_FILTER_STREAM_H
#define ENGINE_FILTER_STREAM_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/dsp/filter/iir_filter.h>
#include <mne/engine/engine_global.h>
#include <mne/engine/node.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Filters every block with second-order sections of a Butterworth design (IIRFilter::designButterworth), carrying
 * the state of each section from block to block. The result is causal and does not depend on how the stream is cut
 * into blocks: it equals IIRFilter::applySos over the whole recording bit for bit. Stimulus channels pass unfiltered,
 * so triggers keep their values for the nodes downstream.
 *
 * @brief Causal Butterworth filter node: low-, high-, band-pass or band-stop, state carried across blocks.
 *
 * @snippet ex_engine/main.cpp engine_graph
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT FilterStream : public Node
{
public:
    /** @brief Filter type, order, cut-offs and channels. */
    struct Settings
    {
        IIRFilter::FilterType type = IIRFilter::BandPass; /**< Low-pass, high-pass, band-pass or band-stop. */
        int order = 4;                                    /**< Butterworth order, at least one. */
        double l_freq = 1.0;                              /**< Lower cut-off in Hz: high-pass, band-pass and band-stop. */
        double h_freq = 40.0;                             /**< Upper cut-off in Hz: low-pass, band-pass and band-stop. */
        std::vector<int> picks{};                         /**< Rows to filter; empty for every channel that is not a stimulus channel. */
    };

    //=========================================================================================================
    /**
     * @param[in] settings   Filter type, order, cut-offs and channels.
     */
    explicit FilterStream(Settings settings);

    /** @return Type "filter_stream", input "in", output "out", allocation-free. */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * Designs the sections for the input's sampling rate and allocates their state.
     *
     * @param[in] inputs        One signal.
     * @param[in] max_samples   Most samples per block.
     *
     * @return The same signal, or InvalidParameter (a cut-off not between 0 and the Nyquist frequency, a pick out of
     *         range) or ShapeMismatch (not one input).
     */
    [[nodiscard]] EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) override;

    //=========================================================================================================
    /**
     * Copies the block to the output and filters the picked rows in place.
     *
     * @param[in] inputs    One block.
     * @param[in] outputs   One block of the same shape.
     *
     * @return Nothing, or NotPrepared / ShapeMismatch.
     */
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override;

    /** @return The channels: each is copied and filtered on its own, so a team can split them. @since 3.0.0 */
    [[nodiscard]] Eigen::Index partition_units() const noexcept override;

    //=========================================================================================================
    /**
     * Copies and filters the channels [@p first, @p end) of one block, as process() does for all of them.
     *
     * @param[in] inputs    One block.
     * @param[in] outputs   One block of the same shape.
     * @param[in] first     First channel.
     * @param[in] end       One past the last channel.
     *
     * @return Nothing, or NotPrepared / ShapeMismatch.
     *
     * @since 3.0.0
     */
    BlockResult process_partition(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs, Eigen::Index first,
                                  Eigen::Index end) noexcept MNE_NONBLOCKING override;

    /** Clears the state of every section. */
    void reset() noexcept override;

    /** @return The settings. */
    [[nodiscard]] const Settings& settings() const;

    /** @return The second-order sections of the last prepare(); empty before. */
    [[nodiscard]] const std::vector<IIRBiquad>& sections() const;

private:
    Settings m_settings;
    std::vector<IIRBiquad> m_sections; /**< Second-order sections for the input's sampling rate. */
    std::vector<int> m_rows;           /**< Rows that are filtered. */
    Eigen::MatrixXd m_state;           /**< Rows by (2 * sections): s1, s2 of each section. */
    Eigen::Index m_channels = 0;       /**< Rows of the input. */
};

} // namespace mne

#endif // ENGINE_FILTER_STREAM_H
