//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     filter_stream.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    FilterStream: causal IIR filtering of a stream (Butterworth, Chebyshev I and II, elliptic, Bessel), block by block.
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

#include <memory>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

enum class IirFamily;

//=============================================================================================================
/**
 * Filters every block with second-order sections of an IIR design - Butterworth (IIRFilter::designButterworth), or
 * Chebyshev I, Chebyshev II, elliptic or Bessel (iirfilter_zpk() and zpk_to_sos(), as scipy.signal.iirfilter) - carrying
 * the state of each section from block to block. The result is causal and does not depend on how the stream is cut
 * into blocks: it equals IIRFilter::applySos over the whole recording bit for bit. Stimulus channels pass unfiltered,
 * so triggers keep their values for the nodes downstream. Type, order and cut-offs are live parameters: a change is
 * designed on the control thread and swapped in at a block boundary (CompiledGraph::set_parameter()).
 *
 * @brief Causal IIR filter node: low-, high-, band-pass or band-stop of a chosen family, state carried across blocks.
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
        IirFamily family{};                               /**< The prototype (iir_design.h): Butterworth (the default), Chebyshev I and II, elliptic, Bessel (since 3.0.0). */
        double rp = 1.0;                                  /**< Pass-band ripple in dB of Chebyshev I and elliptic filters (since 3.0.0). */
        double rs = 40.0;                                 /**< Stop-band attenuation in dB of Chebyshev II and elliptic filters (since 3.0.0). */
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

    /** @return The second-order sections in effect; empty before prepare(). Read it while the graph does not run. */
    [[nodiscard]] const std::vector<IIRBiquad>& sections() const;

    //=========================================================================================================
    /**
     * @return The live parameters: type (a choice), order, l_freq and h_freq, all applied at a block boundary; the
     *         descriptions NodeRegistry gives for "filter_stream" and "filter_bandpass".
     *
     * @since 3.0.0
     */
    [[nodiscard]] static std::vector<NodeParameterInfo> parameter_infos();

    /** @return parameter_infos(). @since 3.0.0 */
    [[nodiscard]] std::vector<NodeParameterInfo> parameters() const override;

    //=========================================================================================================
    /**
     * @param[in] id   "type", "order", "l_freq" or "h_freq".
     *
     * @return The value set last, or InvalidParameter.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<NodeParameterValue> parameter(std::string_view id) const override;

    //=========================================================================================================
    /**
     * Designs the sections for the new type, order or cut-off and allocates their state; the commit swaps them in,
     * keeping the state of every section if the number of sections stays the same, so the output continues
     * without a reset.
     *
     * @param[in] id      "type", "order", "l_freq" or "h_freq".
     * @param[in] value   The new value.
     *
     * @return The change, nullptr before prepare() (the value is taken at once), or InvalidParameter (a cut-off
     *         that does not fit the sampling rate or the other cut-off).
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::unique_ptr<ParameterChange>> stage_parameter(std::string_view id, const NodeParameterValue& value) override;

private:
    class SectionsChange;

    /** The sections of @p settings for @p sfreq, or InvalidParameter. */
    [[nodiscard]] static EngineExpected<std::vector<IIRBiquad>> design(const Settings& settings, double sfreq);

    Settings m_settings;
    std::vector<IIRBiquad> m_sections; /**< Second-order sections for the input's sampling rate. */
    std::vector<int> m_rows;           /**< Rows that are filtered. */
    Eigen::MatrixXd m_state;           /**< Rows by (2 * sections): s1, s2 of each section. */
    Eigen::Index m_channels = 0;       /**< Rows of the input. */
    double m_sfreq = 0.0;              /**< Sampling rate of the input; 0 before prepare(). */
};

} // namespace mne

#endif // ENGINE_FILTER_STREAM_H
