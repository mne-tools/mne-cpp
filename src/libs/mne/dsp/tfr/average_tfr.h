//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     average_tfr.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March 2026
 * @brief    Time-frequency power of channels, as mne.time_frequency.AverageTFR, by complex Morlet wavelets or by
 *           multitapers.
 *
 * The complex Morlet wavelet ψ(t) = π^{-1/4} · e^{i2πf₀t} · e^{-t²/2σ²}
 * is a Gaussian-modulated complex exponential and is by far the most
 * popular wavelet for electrophysiological time-frequency analysis. At each
 * analysis frequency @c f the wavelet is dilated so the number of cycles
 * inside the Gaussian envelope (parameter @c n_cycles, typically 5–7)
 * stays approximately constant; this gives a logarithmically scaled
 * resolution Δt ∝ 1/f, Δf ∝ f matching the wavelet uncertainty principle.
 *
 * The TFR is evaluated as a convolution of the signal with each wavelet
 * — implemented in the frequency domain via FFT × FFT multiplication —
 * yielding a complex time-frequency tensor whose squared magnitude is the
 * instantaneous power and whose argument is the instantaneous phase.
 * Trial-wise averaging of the complex tensor gives the inter-trial phase
 * coherence (ITPC / phase-locking factor); averaging the power gives the
 * event-related spectral perturbation (ERSP).
 *
 * The multitaper TFR replaces the wavelet by frequency-specific DPSS wavelets
 * (as mne.time_frequency.tfr_array_multitaper) or applies the multitaper PSD
 * to consecutive overlapping windows; its frequency resolution is set by the
 * time-half-bandwidth product rather than scaling with frequency, which suits
 * broadband or high-frequency activity such as high gamma.
 */

#ifndef DSP_AVERAGE_TFR_H
#define DSP_AVERAGE_TFR_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/dsp/dsp_global.h>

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
 * @brief Time-frequency power of channels (channels x frequencies x times), as mne.time_frequency.AverageTFR,
 * computed by morlet(), multitaper() or multitaperSlidingWindow().
 *
 * morlet() convolves each channel (via FFT) with a complex Morlet wavelet per centre frequency f whose
 * time-domain standard deviation is σ_t = nCycles / (2π·f); the power at every sample is |convolution|².
 *
 * @snippet ex_dsp_spectral/main.cpp morlet_tfr_compute
 */
class DSPSHARED_EXPORT AverageTFR
{
public:
    //=========================================================================================================
    /**
     * Compute the Morlet power of every (selected) channel of a data matrix, as
     * mne.time_frequency.tfr_array_morlet(..., output="power") for one epoch.
     *
     * @param[in] matData   Data matrix (n_channels × n_samples); a single channel is a 1 × n_samples row.
     * @param[in] dSFreq    Sampling frequency in Hz.
     * @param[in] freqs     Centre frequencies in Hz.
     * @param[in] dNCycles  Number of wavelet cycles (controls time–frequency trade-off; default 7).
     * @param[in] vecPicks  Channel row indices; empty = all channels.
     * @return              The AverageTFR: per selected channel n_freqs × n_samples, vecTimes = sample times.
     */
    static AverageTFR morlet(const Eigen::MatrixXd& matData,
                             double dSFreq,
                             const Eigen::RowVectorXd& freqs,
                             double dNCycles = 7.0,
                             const Eigen::RowVectorXi& vecPicks = Eigen::RowVectorXi());

    //=========================================================================================================
    /**
     * Compute multitaper power at every sample with frequency-specific DPSS wavelets, as
     * mne.time_frequency.tfr_array_multitaper(..., output="power") does for one epoch.
     *
     * @param[in] matData        Data matrix (n_channels × n_times).
     * @param[in] sfreq          Sampling frequency in Hz.
     * @param[in] freqs          Frequencies of interest in Hz.
     * @param[in] nCycles        Number of cycles in each wavelet (default 7).
     * @param[in] timeBandwidth  Time-bandwidth product; floor(timeBandwidth - 1) tapers (default 4).
     * @param[in] zeroMean       Make each wavelet zero mean (default true).
     * @return                   The AverageTFR: per channel n_freqs × n_times, vecTimes = sample times.
     */
    static AverageTFR multitaper(const Eigen::MatrixXd& matData,
                                 double sfreq,
                                 const Eigen::RowVectorXd& freqs,
                                 double nCycles = 7.0,
                                 double timeBandwidth = 4.0,
                                 bool zeroMean = true);

    //=========================================================================================================
    /**
     * Compute a sliding-window multitaper TFR for every channel of a data matrix: the multitaper PSD of
     * consecutive overlapping windows.
     *
     * @param[in] matData         Data matrix (n_channels × n_times).
     * @param[in] sfreq           Sampling frequency in Hz.
     * @param[in] windowSize      Analysis window length in samples (default 256).
     * @param[in] stepSize        Step size in samples; -1 → windowSize / 2.
     * @param[in] halfBandwidth   Half-bandwidth parameter (NW); default 4.0.
     * @param[in] nTapers         Number of DPSS tapers; -1 → floor(2*halfBandwidth - 1).
     * @return                    The AverageTFR: per channel n_freqs × n_windows, vecTimes = window centres.
     */
    static AverageTFR multitaperSlidingWindow(const Eigen::MatrixXd& matData,
                                              double sfreq,
                                              int windowSize = 256,
                                              int stepSize = -1,
                                              double halfBandwidth = 4.0,
                                              int nTapers = -1);

    //=========================================================================================================
    /**
     * Build a complex Morlet wavelet for a given frequency, as mne.time_frequency.morlet does:
     * sampled out to 5 σ_t on either side of a sample at t = 0 and scaled to norm √2.
     *
     * @param[in]  dFreq     Centre frequency in Hz.
     * @param[in]  dSFreq    Sampling frequency in Hz.
     * @param[in]  dNCycles  Number of cycles.
     * @param[out] halfLen   Half-length of the returned wavelet in samples.
     * @param[in]  bZeroMean Subtract the admissibility offset (zero_mean in MNE-Python).
     * @return               Complex wavelet column vector of length 2·halfLen+1.
     */
    static Eigen::VectorXcd morletWavelet(double dFreq, double dSFreq, double dNCycles, int& halfLen, bool bZeroMean = false);

    //=========================================================================================================
    // Results of morlet(), multitaper() and multitaperSlidingWindow()

    std::vector<Eigen::MatrixXd> tfrData; ///< One matrix per channel, each n_freqs × n_times (power)
    Eigen::RowVectorXd vecFreqs;          ///< Frequency axis in Hz
    Eigen::RowVectorXd vecTimes;          ///< Time axis in seconds (sample times, or window centres)

private:
    /** The Morlet power (n_freqs × n_samples) of one channel. */
    static Eigen::MatrixXd morletPower(const Eigen::RowVectorXd& vecData,
                                       double dSFreq,
                                       const Eigen::RowVectorXd& freqs,
                                       double dNCycles);

    /** Return the smallest power of 2 ≥ n. */
    static int nextPow2(int n);
};

} // namespace mne

#endif // DSP_AVERAGE_TFR_H
