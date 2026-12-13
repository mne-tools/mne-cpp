//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     resample.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March 2026
 * @brief    Declaration of Resample — polyphase anti-aliased rational resampling for MEG/EEG data.
 *
 * Algorithm:
 *   Given input rate oldSFreq and target rate newSFreq, the rational ratio p/q is computed after
 *   GCD reduction.  An anti-aliasing low-pass FIR is built using a Hamming-windowed sinc with
 *   cutoff = min(p,q) / (2·max(p,q)) (as a fraction of the upsampled Nyquist).  The filter is
 *   evaluated lazily via the polyphase identity:
 *
 *       y[m] = p · Σ_j  h[m·q − j·p] · x[j]
 *
 *   where the summation is restricted to j values for which the tap index m·q − j·p lies in [0, L−1].
 *   No explicit upsampling (inserting p−1 zeros) is performed.
 *
 *   The filter delay (halfLen = nZeros · max(p,q) samples at the upsampled rate) is absorbed into
 *   the output indexing so that the first output sample corresponds to the first input sample.
 *
 * Reference: similar approach to scipy.signal.resample_poly.
 *
 * resampleFft() resamples in the frequency domain as mne.io.Raw.resample does with its defaults, for results equal
 * to MNE-Python's.
 */

#ifndef RESAMPLE_DSP_H
#define RESAMPLE_DSP_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/dsp/dsp_global.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Polyphase anti-aliased rational resampling for MEG/EEG data.
 *
 * @snippet ex_dsp_spectral/main.cpp resample_usage
 */
class DSPSHARED_EXPORT Resample
{
public:
    //=========================================================================================================
    /**
     * Resample a single-channel row vector from @p dOldSFreq to @p dNewSFreq.
     *
     * The ratio is reduced to its lowest terms p/q via GCD, then a polyphase Hamming-windowed sinc
     * filter is applied.  The output length is ceil(nSamples · p / q).
     *
     * @param[in] vecData    Input row vector (calibrated, SI units).
     * @param[in] dNewSFreq  Target sampling frequency in Hz.
     * @param[in] dOldSFreq  Original sampling frequency in Hz.
     * @param[in] iNZeros    Number of sinc zero-crossings on each side of the kernel (default 10).
     *                        Higher values give better stopband attenuation at the cost of speed.
     *
     * @return Resampled row vector.
     */
    static Eigen::RowVectorXd resample(const Eigen::RowVectorXd& vecData,
                                       double dNewSFreq,
                                       double dOldSFreq,
                                       int iNZeros = 10);

    //=========================================================================================================
    /**
     * Resample every row of a data matrix.
     *
     * @param[in] matData    Input matrix (n_channels × n_samples).
     * @param[in] dNewSFreq  Target sampling frequency in Hz.
     * @param[in] dOldSFreq  Original sampling frequency in Hz.
     * @param[in] vecPicks   Optional channel indices to resample; if empty all rows are processed.
     *                        Non-selected rows are returned at their original length — in practice
     *                        always pass picks or leave empty for a uniform matrix result.
     * @param[in] iNZeros    Sinc zero-crossings per side (default 10).
     *
     * @return Resampled matrix (n_channels × n_new_samples).
     */
    static Eigen::MatrixXd resampleMatrix(const Eigen::MatrixXd& matData,
                                          double dNewSFreq,
                                          double dOldSFreq,
                                          const Eigen::RowVectorXi& vecPicks = Eigen::RowVectorXi(),
                                          int iNZeros = 10);

    //=========================================================================================================
    /**
     * Resamples every row in the frequency domain, as @c mne.io.Raw.resample and @c mne.filter.resample do with
     * their defaults (method "fft", npad "auto", window "auto" = boxcar, pad "auto" = "reflect_limited"): each
     * row is padded by odd reflection about its end samples to a power of two (at least min(n / 8, 100) samples
     * on each side), transformed, cut or zero-padded to the new length in the frequency domain and transformed
     * back, and the padding is removed. Unlike resample(), the ratio need not be rational.
     *
     * With @p npad given (mne.filter.resample's default is 100) each row is padded by that many samples on both
     * sides instead.
     *
     * @param[in] matData    Input matrix (n_channels × n_samples).
     * @param[in] dNewSFreq  Target sampling frequency in Hz (or the factor to upsample by).
     * @param[in] dOldSFreq  Original sampling frequency in Hz (or the factor to downsample by).
     * @param[in] npad       The padding on each side; negative for "auto".
     *
     * @return The resampled matrix (n_channels × resampledLength()); @p matData if the rates are equal.
     *
     * @since 3.0.0
     */
    static Eigen::MatrixXd resampleFft(const Eigen::MatrixXd& matData, double dNewSFreq, double dOldSFreq, Eigen::Index npad = -1);

    //=========================================================================================================
    /**
     * @param[in] nSamples   Number of samples at the original rate.
     * @param[in] dNewSFreq  Target sampling frequency in Hz.
     * @param[in] dOldSFreq  Original sampling frequency in Hz.
     *
     * @return The number of samples resampleFft() returns, max(round(nSamples · dNewSFreq / dOldSFreq), 1), as
     *         in MNE-Python.
     *
     * @since 3.0.0
     */
    static Eigen::Index resampledLength(Eigen::Index nSamples, double dNewSFreq, double dOldSFreq);

    //=========================================================================================================
    /**
     * Resamples every row by polyphase filtering as mne.filter.resample(x, up, down, method="polyphase") does
     * with its defaults: the output has round(n · up / down) samples, the ratio of that to n in lowest terms
     * (p / q) is applied by scipy.signal.resample_poly with the low-pass firwin(20 max(p, q) + 1, 1 / max(p, q),
     * window=("kaiser", 5.0)) and the rows extended by reflection ("reflect").
     *
     * @param[in] matData   Input matrix (n_channels × n_samples).
     * @param[in] up        The factor to upsample by.
     * @param[in] down      The factor to downsample by.
     *
     * @return The resampled matrix (n_channels × round(n_samples · up / down)).
     *
     * @since 3.0.0
     */
    static Eigen::MatrixXd resamplePolyphase(const Eigen::MatrixXd& matData, double up, double down);

private:
    //=========================================================================================================
    /**
     * Greatest common divisor via Euclidean algorithm.
     */
    static int gcd(int a, int b);

    //=========================================================================================================
    /**
     * Build a Hamming-windowed sinc low-pass FIR kernel scaled by @p p for the polyphase resampler.
     *
     * Length = 2·iNZeros·max(p,q) + 1.  Cutoff = min(p,q) / (2·max(p,q)) as a fraction of the
     * sampling frequency at the upsampled rate (i.e., half that as a fraction of Nyquist).
     * The coefficients are multiplied by @p p so that the unity-gain convention holds after the
     * implicit factor-of-p upsampling.
     *
     * @param[in] p       Upsampling factor (numerator of ratio).
     * @param[in] q       Downsampling factor (denominator of ratio).
     * @param[in] iNZeros Number of zero-crossings per side.
     *
     * @return FIR kernel row vector of length 2·iNZeros·max(p,q) + 1.
     */
    static Eigen::RowVectorXd buildKernel(int p, int q, int iNZeros);

    //=========================================================================================================
    /**
     * Evaluate the polyphase convolution for a single channel.
     *
     * @param[in] vecX    Input samples.
     * @param[in] vecH    FIR kernel from buildKernel() (length L = 2·halfLen+1).
     * @param[in] p       Upsampling factor.
     * @param[in] q       Downsampling factor.
     * @param[in] halfLen L/2 = iNZeros·max(p,q).
     *
     * @return Resampled row vector of length ceil(nIn·p/q).
     */
    static Eigen::RowVectorXd polyphaseConv(const Eigen::RowVectorXd& vecX,
                                            const Eigen::RowVectorXd& vecH,
                                            int p,
                                            int q,
                                            int halfLen);
};

} // namespace mne

#endif // RESAMPLE_DSP_H
