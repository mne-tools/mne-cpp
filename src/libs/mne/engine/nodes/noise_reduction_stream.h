//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     noise_reduction_stream.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    3.0.0
 * @date     December 2026
 * @brief    NoiseReductionStream: SSP, compensation, a causal FIR filter and SPHARA on a stream, each switchable live.
 *
 * The engine node that replaces the MNE Scan 2.x noisereduction plugin (T4.2, D39). Each block passes, in the order
 * of 2.x, the SSP projectors and the compensator of the measurement info, a causal FIR filter (band pass 1-40 Hz,
 * 128 taps, cosine design by default, continued across blocks by overlap-add) and SPHARA. The operators are built on
 * the control side with the kernels of the viewer (DisplayCorrection, RawDisplayBuffer's SPHARA bases), of mne_dsp
 * (FilterKernel, FIRStreamFilter) and swapped in at a block boundary; process() allocates nothing.
 */

#ifndef ENGINE_NOISE_REDUCTION_STREAM_H
#define ENGINE_NOISE_REDUCTION_STREAM_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/core/info.h>
#include <mne/engine/engine_global.h>
#include <mne/engine/node.h>
#include <mne/engine/node_parameter.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Reduces the noise of a stream with the steps of the 2.x noisereduction plugin, each switched on and off live:
 *
 * 1. ssp, compensator: the SSP projectors of the measurement info (every one on), with the columns of bad channels
 *    zeroed, times the compensator of a grade, applied as P * C * x. eeg_reference adds the average reference
 *    projector of the good EEG channels to the measurement info of the output first, as MNE-Python's
 *    set_eeg_reference(projection=True), which an EEG source estimate needs (since 3.0.0; a change restarts the node).
 * 2. filter: a causal FIR filter designed with FilterKernel (filter_type, l_freq, h_freq, taps, transition, design) on
 *    the MEG, EEG, EOG, ECG and EMG channels of filter_channels; the other channels are delayed by the filter's group
 *    delay (taps / 2 samples), so all channels stay aligned. The filter continues across blocks of any size
 *    (FIRStreamFilter, FFT overlap-add), so its output does not depend on the block size.
 * 3. sphara: the SPHARA operator of sphara_system with sphara_first and sphara_second basis functions, after the rows
 *    of bad channels were zeroed.
 *
 * Every change is staged on the control side (new operators, a new filter starting at rest) and swapped in at a block
 * boundary. The node has no published result; its output is the corrected stream. Unlike 2.x, filter_channels selects
 * channels by their kind, not by a part of their name, and SPHARA defaults to VectorView (2.x defaulted to BabyMEG).
 *
 * @brief SSP, compensation, a causal FIR filter and SPHARA on a stream, each switchable at a block boundary.
 *
 * @snippet ex_engine_scan/main.cpp noise_reduction_usage
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT NoiseReductionStream : public Node
{
public:
    /** @brief The steps and their settings, those of the 2.x plugin's panels. @since 3.0.0 */
    struct Settings
    {
        bool ssp = false;                         /**< Apply every SSP projector of the measurement info. */
        bool eeg_reference = false;               /**< Add the EEG average reference projector to the output's measurement info. @since 3.0.0 */
        int compensator = 0;                      /**< Compensation grade (CTF 1-3, BabyMEG 101); 0 for none. */
        bool filter = false;                      /**< Apply the FIR filter. */
        std::string filter_type = "bandpass";     /**< bandpass, lowpass, highpass or bandstop. */
        double l_freq = 1.0;                      /**< Lower edge in Hz (band pass, band stop, high pass). */
        double h_freq = 40.0;                     /**< Upper edge in Hz (band pass, band stop, low pass). */
        int taps = 128;                           /**< Filter order; odd values are lowered by one, as 2.x did. */
        double transition = 0.1;                  /**< Width of the transition bands in Hz. */
        std::string design = "Cosine";            /**< Cosine or Tschebyscheff. */
        std::string filter_channels = "All";      /**< All (MEG, EEG, EOG, ECG and EMG), MEG, EEG, EOG, ECG or EMG. */
        bool sphara = false;                      /**< Apply SPHARA. */
        std::string sphara_system = "VectorView"; /**< VectorView, BabyMEG or EEG. */
        int sphara_first = 102;                   /**< Basis functions of the first sensor group (VectorView gradiometers). */
        int sphara_second = 102;                  /**< Basis functions of the second group (VectorView magnetometers). */
        std::string sphara_dir{};                 /**< Directory of the SPHARA basis files; empty for resources/general/sphara. */
    };

    //=========================================================================================================
    /**
     * A node that takes the measurement info from its input in prepare().
     *
     * @param[in] settings   The steps and their settings.
     */
    explicit NoiseReductionStream(Settings settings);

    ~NoiseReductionStream() override;
    NoiseReductionStream(const NoiseReductionStream&) = delete;
    NoiseReductionStream& operator=(const NoiseReductionStream&) = delete;

    //=========================================================================================================
    /**
     * @param[in] id      "eeg_reference".
     * @param[in] value   Whether the output's measurement info has the EEG average reference projector.
     *
     * @return A new node with the settings and the change, or InvalidParameter.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::shared_ptr<Node>> replacement(std::string_view id, const NodeParameterValue& value) const override;

    /** @return Type "noise_reduction_stream", input "in", output "out"; process() allocates nothing. */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * Takes the measurement info of the input, builds the operators of the active steps and allocates the memory of a
     * block.
     *
     * @param[in] inputs        One signal with measurement info.
     * @param[in] max_samples   Most samples per block.
     *
     * @return The output signal, shaped like the input, or ShapeMismatch.
     */
    [[nodiscard]] EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) override;

    //=========================================================================================================
    /**
     * Applies the active steps to a block, without allocating.
     *
     * @param[in] inputs    One block.
     * @param[in] outputs   One block of the same shape.
     *
     * @return Nothing, or NotPrepared / ShapeMismatch.
     */
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override;

    /** Returns the filter and the delay line to rest. */
    void reset() noexcept override;

    /** @return The settings as set last. */
    [[nodiscard]] const Settings& settings() const noexcept;

    //=========================================================================================================
    /**
     * @return The live parameters, each applied at a block boundary: ssp, compensator, filter, filter_type, l_freq,
     *         h_freq, taps, transition, design, filter_channels, sphara, sphara_system, sphara_first, sphara_second.
     *         The descriptions NodeRegistry gives for "noise_reduction_stream".
     */
    [[nodiscard]] static std::vector<NodeParameterInfo> parameter_infos();

    /** @return parameter_infos(). */
    [[nodiscard]] std::vector<NodeParameterInfo> parameters() const override;

    //=========================================================================================================
    /**
     * @param[in] id   A parameter of parameter_infos().
     *
     * @return The value set last, or InvalidParameter.
     */
    [[nodiscard]] EngineExpected<NodeParameterValue> parameter(std::string_view id) const override;

    //=========================================================================================================
    /**
     * Builds the operators of the changed step for the measurement info of prepare() and stages them; before prepare()
     * the setting is only stored.
     *
     * @param[in] id      A parameter of parameter_infos().
     * @param[in] value   The new value.
     *
     * @return The change, nullptr before prepare(), or InvalidParameter (e.g. a filter edge above Nyquist).
     */
    [[nodiscard]] EngineExpected<std::unique_ptr<ParameterChange>> stage_parameter(std::string_view id, const NodeParameterValue& value) override;

private:
    struct Correction;
    struct Filter;
    struct Sphara;

    /** @return The SSP and compensation step for the settings; inactive if neither applies. */
    [[nodiscard]] std::unique_ptr<Correction> make_correction() const;

    /** @return The filter step for the settings, starting at rest; InvalidParameter for a design that fails. */
    [[nodiscard]] EngineExpected<std::unique_ptr<Filter>> make_filter() const;

    /** @return The SPHARA step for the settings; inactive if off. */
    [[nodiscard]] std::unique_ptr<Sphara> make_sphara() const;

    /** Applies the steps to a block; allocates nothing. */
    void reduce(const BlockView& input, const BlockWriteView& output) noexcept MNE_NONBLOCKING;

    Settings m_settings;                      /**< Control side: the settings as set last. */
    std::shared_ptr<const Info> m_info;       /**< Measurement info of the output: the input's, with the EEG average reference if asked; from prepare(). */
    Eigen::Index m_maxSamples = 0;            /**< Most samples per block; 0 before prepare(). */
    Eigen::MatrixXd m_work;                   /**< A block between the steps. */
    std::unique_ptr<Correction> m_correction; /**< Real-time side: SSP and compensator. */
    std::unique_ptr<Filter> m_filter;         /**< Real-time side: the FIR filter and the delay line. */
    std::unique_ptr<Sphara> m_sphara;         /**< Real-time side: SPHARA. */
};

} // namespace mne

#endif // ENGINE_NOISE_REDUCTION_STREAM_H
