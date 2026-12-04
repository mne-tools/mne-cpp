//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fir_stream_filter.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    FIRStreamFilter, a causal FIR filter that keeps its state between blocks, its block-free reference and
 *           minimum_phase_fir().
 *
 * The streaming counterpart of OverlapAddFilter for real-time threads: the constructor is the prepare step and
 * allocates everything, process() filters a block in place and allocates nothing. Short kernels (a minimum-phase
 * design, see minimum_phase_fir()) run as a direct convolution, long ones by FFT overlap-add on a plan made in the
 * constructor. Both continue across blocks of any length up to the prepared one, so the output does not depend on
 * how a recording is cut into blocks.
 */

#ifndef DSP_FIR_STREAM_FILTER_H
#define DSP_FIR_STREAM_FILTER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/realtime.h>
#include <mne/dsp/dsp_global.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * The minimum-phase filter with the magnitude response of @p coefficients, by the homomorphic (cepstral) method of
 * scipy.signal.minimum_phase(h, "homomorphic", half=False): the real cepstrum of log|H| is folded onto positive
 * quefrencies and transformed back. A linear-phase design delays every frequency by half its length; its
 * minimum-phase counterpart has the same magnitude and the least delay a causal filter of that magnitude can have,
 * which is what real-time nodes need (FIRStreamFilter). Zeros of |H| are lifted to 1e-7 of its smallest positive
 * value, so stopbands deeper than about -140 dB come out shallower; the passband agrees within about 1e-3.
 *
 * @param[in] coefficients   A real impulse response, usually linear-phase, e.g. from FIRFilter::designMne().
 * @param[in] n_fft          Transform length, rounded up to a power of two of at least the taps; 0 for scipy's
 *                           default, the power of two of at least 200 * (taps - 1), which keeps the aliasing of the
 *                           cepstrum small.
 *
 * @return As many taps as @p coefficients; for fewer than two taps, @p coefficients.
 *
 * @snippet ex_dsp_streaming/main.cpp fir_stream_usage
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Eigen::RowVectorXd minimum_phase_fir(const Eigen::RowVectorXd& coefficients, Eigen::Index n_fft = 0);

//=============================================================================================================
/**
 * Filters every row of @p data causally with @p coefficients over the whole recording, starting at rest:
 * y[n] = sum over k of h[k] x[n - k], with x[n] = 0 before the first sample. The block-free reference of
 * FIRStreamFilter; the direct method computes exactly this sum, in the same order.
 *
 * @param[in] data           Channels by samples.
 * @param[in] coefficients   Impulse response h, at least one tap.
 *
 * @return The filtered data, as many samples as @p data (the output lags by the filter's group delay).
 *
 * @snippet ex_dsp_streaming/main.cpp fir_stream_usage
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Eigen::MatrixXd fir_filter_causal(const Eigen::MatrixXd& data, const Eigen::RowVectorXd& coefficients);

//=============================================================================================================
/**
 * A causal FIR filter for blocks of acquired data: one history per channel carries the filter from block to
 * block, so filtering a stream block by block gives what fir_filter_causal() gives for the whole recording. With
 * Method::Direct the result is bit-identical; with Method::OverlapAdd (FFT) it is equal within about 1e-12 of the
 * output's largest magnitude (the rounding of the transforms). The constructor allocates the histories, the FFT
 * plan and the buffers of a block of at most @p max_samples samples; process() and reset() allocate nothing.
 *
 * @brief Causal FIR filter that keeps its state between blocks; direct or FFT overlap-add, allocation-free.
 *
 * @snippet ex_dsp_streaming/main.cpp fir_stream_usage
 *
 * @since 3.0.0
 */
class DSPSHARED_EXPORT FIRStreamFilter
{
public:
    /** @brief How a block is filtered. */
    enum class Method
    {
        Auto,      /**< Direct for at most kDirectTaps taps, otherwise OverlapAdd. */
        Direct,    /**< Time-domain convolution, taps x samples per channel; bit-identical to fir_filter_causal(). */
        OverlapAdd /**< FFT of each block, multiplied with the kernel's spectrum, tails added to the next blocks. */
    };

    /** Longest kernel Method::Auto convolves directly. */
    static constexpr Eigen::Index kDirectTaps = 64;

    /** A filter without coefficients; process() rejects every block. */
    FIRStreamFilter();

    //=========================================================================================================
    /**
     * The real-time standard's prepare step: allocates the history of every channel and, for the FFT method, the
     * plan and the buffers of one block.
     *
     * @param[in] coefficients   Impulse response, at least one tap; empty passes data through.
     * @param[in] channels       Rows of every block.
     * @param[in] max_samples    Most samples of a block, at least one.
     * @param[in] method         Direct, OverlapAdd, or chosen by the number of taps.
     */
    FIRStreamFilter(const Eigen::RowVectorXd& coefficients, int channels, Eigen::Index max_samples, Method method = Method::Auto);

    ~FIRStreamFilter();
    FIRStreamFilter(FIRStreamFilter&& other) noexcept;
    FIRStreamFilter& operator=(FIRStreamFilter&& other) noexcept;
    FIRStreamFilter(const FIRStreamFilter&) = delete;
    FIRStreamFilter& operator=(const FIRStreamFilter&) = delete;

    //=========================================================================================================
    /**
     * Filters @p block in place, continuing from the previous block; allocates nothing.
     *
     * @param[in, out] block   The next samples of every channel, channels() rows and at most max_samples() columns.
     *
     * @return false, with block and state unchanged, for another number of rows or more samples.
     */
    bool process(Eigen::Ref<Eigen::MatrixXd> block) noexcept MNE_NONBLOCKING;

    /** Returns every channel to rest, as before the first block; allocates nothing. */
    void reset() noexcept MNE_NONBLOCKING;

    /** @return Rows expected by process(). */
    [[nodiscard]] int channels() const noexcept;

    /** @return Most samples of a block. */
    [[nodiscard]] Eigen::Index max_samples() const noexcept;

    /** @return Direct or OverlapAdd; Auto resolved by the number of taps. */
    [[nodiscard]] Method method() const noexcept;

    /** @return The impulse response. */
    [[nodiscard]] const Eigen::RowVectorXd& coefficients() const noexcept;

private:
    struct Spectrum;

    /** Direct convolution of one block. */
    void process_direct(Eigen::Ref<Eigen::MatrixXd> block) noexcept MNE_NONBLOCKING;

    /** FFT overlap-add of one block. */
    void process_overlap_add(Eigen::Ref<Eigen::MatrixXd> block) noexcept MNE_NONBLOCKING;

    Eigen::RowVectorXd m_coefficients;    /**< h, oldest tap weight first: y[n] = sum h[k] x[n - k]. */
    Eigen::RowVectorXd m_reversed;        /**< h reversed, for the direct dot products. */
    Eigen::MatrixXd m_history;            /**< Direct: the last taps - 1 inputs per channel (rows: channels). OverlapAdd: the tails. */
    Eigen::RowVectorXd m_line;            /**< Direct: history and block of one channel, taps - 1 + max_samples. */
    Eigen::Index m_maxSamples = 0;        /**< Most samples of a block. */
    Method m_method = Method::Direct;     /**< Resolved method. */
    std::unique_ptr<Spectrum> m_spectrum; /**< OverlapAdd: plan, kernel spectrum and transform buffers. */
};

} // namespace mne

#endif // DSP_FIR_STREAM_FILTER_H
