//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2014-2026 MNE-CPP Authors
 *
 * @file     noise_psd_stream.h
 * @author   Limin Sun <limin.sun@childrens.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     August, 2014
 * @brief    Streaming noise power-spectral-density estimation from streaming data blocks.
 *
 * NoisePSDStream accumulates a configurable number of contiguous data blocks, splits them into complete
 * FFT-length segments and averages their Hann-windowed periodograms into a one-sided PSD in dB re
 * unit^2/Hz, the same estimate as scipy.signal.welch with no overlap and no detrending. Longer
 * accumulation windows trade temporal responsiveness for spectral variance reduction. It is
 * synchronous: call it from whichever thread receives the data.
 *
 * This estimate feeds live noise-spectrum displays and complements @ref mne::CovarianceStream whenever a quick
 * frequency-domain view of the noise floor is more informative than the full channel–channel
 * covariance matrix.
 */

#ifndef ENGINE_NOISE_PSD_STREAM_H
#define ENGINE_NOISE_PSD_STREAM_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/engine/engine_global.h>
#include <mne/engine/node.h>
#include <mne/engine/node_parameter.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <unsupported/Eigen/FFT>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <optional>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Estimates the noise power spectral density of streaming data.
 *
 * @snippet ex_engine_streams/main.cpp rt_noise_usage
 */
class ENGINESHARED_EXPORT NoisePSDStream : public Node
{
public:
    //=========================================================================================================
    /**
     * @param[in] fftLength   Number of samples per FFT segment.
     * @param[in] sfreq       Sampling frequency in Hz; 0 to take it from the input in prepare().
     * @param[in] blocks      Number of blocks to accumulate before a spectrum is estimated (at least 1).
     */
    NoisePSDStream(int fftLength, double sfreq, int blocks = 10);

    //=========================================================================================================
    /**
     * Adds a block of data and returns the spectrum once enough blocks have arrived.
     *
     * Blocks may have any number of samples; a block with another number of channels than the blocks
     * before it starts the accumulation over.
     *
     * @param[in] data   A block of data, channels by samples.
     *
     * @return The PSD in dB re unit^2/Hz, channels by fftLength / 2 + 1 frequencies, once the configured
     *         number of blocks has arrived, after which the next estimate starts from nothing; no value
     *         before that.
     */
    std::optional<Eigen::MatrixXd> estimate_spectrum(const Eigen::MatrixXd& data);

    /** @return The last spectrum process() estimated; no value before. @since 3.0.0 */
    [[nodiscard]] const std::optional<Eigen::MatrixXd>& spectrum() const;

    /** @return Type "noise_psd_stream", input "in", no output; process() allocates nothing. @since 3.0.0 */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * Takes the sampling rate from the input if the node has none, allocates the samples of one estimate, the
     * spectrum and the FFT plan; starts a new estimate.
     *
     * @param[in] inputs        One signal.
     * @param[in] max_samples   Most samples per block.
     *
     * @return No outputs, or ShapeMismatch (not one input, no sampling rate).
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) override;

    //=========================================================================================================
    /**
     * Adds a block like estimate_spectrum() and keeps the spectrum when one is complete, in the memory
     * prepare() allocated.
     *
     * @param[in] inputs    One block.
     * @param[in] outputs   None.
     *
     * @return Nothing, or NotPrepared / ShapeMismatch.
     *
     * @since 3.0.0
     */
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override;

    /** Starts a new estimate. @since 3.0.0 */
    void reset() noexcept override;

    //=========================================================================================================
    /**
     * @return The live parameters fft_length and blocks, both applied by restart; the descriptions NodeRegistry gives
     *         for "noise_psd_stream".
     *
     * @since 3.0.0
     */
    [[nodiscard]] static std::vector<NodeParameterInfo> parameter_infos();

    /** @return parameter_infos(). @since 3.0.0 */
    [[nodiscard]] std::vector<NodeParameterInfo> parameters() const override;

    //=========================================================================================================
    /**
     * @param[in] id   "fft_length" or "blocks".
     *
     * @return Its value, or InvalidParameter.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<NodeParameterValue> parameter(std::string_view id) const override;

    //=========================================================================================================
    /**
     * @param[in] id      "fft_length" or "blocks".
     * @param[in] value   The new value.
     *
     * @return A new node with the sampling rate of this one, or InvalidParameter.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::shared_ptr<Node>> replacement(std::string_view id, const NodeParameterValue& value) const override;

private:
    //=========================================================================================================
    /**
     * Allocates the transform buffers and the density for @p channels and makes the FFT plan.
     *
     * @param[in] channels   Rows of the data.
     */
    void allocate_workspace(Eigen::Index channels);

    //=========================================================================================================
    /**
     * Estimates the spectrum of the accumulated samples; allocates nothing.
     *
     * @param[out] spectrum   Channels by fftLength / 2 + 1 frequencies.
     */
    void estimate(Eigen::Ref<Eigen::MatrixXd> spectrum) noexcept MNE_NONBLOCKING;

    //=========================================================================================================
    /**
     * Appends a block to the accumulated samples and estimates the spectrum once enough blocks have arrived;
     * allocates nothing.
     *
     * @param[in] block   A block that fits the samples prepare() allocated.
     */
    void add_block(const BlockView& block) noexcept MNE_NONBLOCKING;

    int m_fftLength;                           /**< Samples per FFT segment. */
    double m_sfreq;                            /**< Sampling frequency in Hz. */
    int m_blocks;                              /**< Blocks per estimate. */
    std::vector<double> m_window;              /**< Hann window without its zero end points, like hann(fftLength + 2)[1:-1]. */
    Eigen::MatrixXd m_data;                    /**< Accumulated samples in the first m_filled columns. */
    Eigen::Index m_filled = 0;                 /**< Samples in m_data. */
    int m_received = 0;                        /**< Blocks in m_data. */
    bool m_prepared = false;                   /**< prepare() allocated the samples and the spectrum. */
    Eigen::FFT<double> m_fft;                  /**< Half-spectrum transform; its plan is made before the first block. */
    Eigen::VectorXd m_segment;                 /**< One windowed segment of one channel. */
    Eigen::VectorXcd m_bins;                   /**< Its half spectrum. */
    Eigen::MatrixXd m_density;                 /**< Summed one-sided densities, channels by frequencies. */
    Eigen::MatrixXd m_spectrumStorage;         /**< Memory of the first spectrum, moved into m_spectrum. */
    std::optional<Eigen::MatrixXd> m_spectrum; /**< Last spectrum of process(). */
};

} // namespace mne

#endif // ENGINE_NOISE_PSD_STREAM_H
