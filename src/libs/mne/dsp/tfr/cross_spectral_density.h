//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     cross_spectral_density.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Cross-spectral density between channels, as mne.time_frequency.CrossSpectralDensity, estimated with
 *           multitapers, Fourier segments or Morlet wavelets.
 *
 * The cross-spectral density matrix is the frequency-domain counterpart of
 * the time-domain covariance and the central quantity behind coherence,
 * phase-locking value and weighted phase-lag index connectivity measures.
 * For each requested frequency the estimator computes the average outer
 * product @c X(f) · X(f)ᴴ of the complex Fourier coefficients across
 * windowed segments (and, optionally, across multitaper eigenspectra),
 * yielding the @c (n_channels × n_channels) Hermitian CSD matrix per
 * frequency bin.
 *
 * Both Welch-style segmenting (overlapping Hann-windowed segments) and
 * multitaper averaging (Slepian / DPSS tapers via @ref mne::DPSS) are supported
 * to trade between spectral leakage, bias and variance. The output is
 * compatible with the connectivity routines in mne_connectivity.
 */

#ifndef DSP_CROSS_SPECTRAL_DENSITY_H
#define DSP_CROSS_SPECTRAL_DENSITY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/dsp/dsp_global.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Dense>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class Projection;

//=============================================================================================================
/**
 * @brief Cross-spectral density between channels, as mne.time_frequency.CrossSpectralDensity: estimated by
 * multitaper() (DPSS tapers, csd_multitaper), fourier() (Welch-style segments, csd_fourier) or morlet() (Morlet
 * wavelets, csd_morlet), and then holding one CSD matrix per frequency and their mean.
 *
 * @snippet ex_dsp_spectral/main.cpp csd_compute
 */
class DSPSHARED_EXPORT CrossSpectralDensity
{
public:
    CrossSpectralDensity();                                                 /**< An empty CSD. */
    CrossSpectralDensity(const CrossSpectralDensity& other);                /**< @param[in] other   The CSD to copy. */
    CrossSpectralDensity(CrossSpectralDensity&& other) noexcept;            /**< @param[in] other   The CSD to move. */
    CrossSpectralDensity& operator=(const CrossSpectralDensity& other);     /**< @param[in] other   The CSD to copy. @return This CSD. */
    CrossSpectralDensity& operator=(CrossSpectralDensity&& other) noexcept; /**< @param[in] other   The CSD to move. @return This CSD. */
    ~CrossSpectralDensity();

    //=========================================================================================================
    /**
     * Compute CSD using multitaper (DPSS) spectral estimation.
     *
     * @param[in] matData        Data matrix (n_channels × n_samples).
     * @param[in] sfreq          Sampling frequency in Hz.
     * @param[in] fmin           Minimum frequency of interest in Hz (default 0).
     * @param[in] fmax           Maximum frequency in Hz; -1 → Nyquist (default -1).
     * @param[in] halfBandwidth  Half-bandwidth parameter (NW) for DPSS tapers (default 4).
     * @param[in] nTapers        Number of tapers; -1 → as MNE-Python: those of the first floor(2*halfBandwidth)
     *                           with concentration > 0.9 (default -1).
     * @return                   The CrossSpectralDensity with per-frequency and mean CSD matrices.
     */
    static CrossSpectralDensity multitaper(const Eigen::MatrixXd& matData,
                                           double sfreq,
                                           double fmin = 0.0,
                                           double fmax = -1.0,
                                           double halfBandwidth = 4.0,
                                           int nTapers = -1);

    //=========================================================================================================
    /**
     * Compute CSD using Welch-style Fourier segmented estimation. Each segment is treated like an epoch of
     * mne.time_frequency.csd_array_fourier (demeaned, Hann window, same scaling); DC is never returned.
     *
     * @param[in] matData   Data matrix (n_channels × n_samples).
     * @param[in] sfreq     Sampling frequency in Hz.
     * @param[in] fmin      Minimum frequency of interest in Hz (default 0).
     * @param[in] fmax      Maximum frequency in Hz; -1 → Nyquist (default -1).
     * @param[in] nFft      FFT / segment length in samples (default 256).
     * @param[in] overlap   Fractional overlap between adjacent segments, in [0, 1) (default 0.5).
     * @return              The CrossSpectralDensity with per-frequency and mean CSD matrices.
     */
    static CrossSpectralDensity fourier(const Eigen::MatrixXd& matData,
                                        double sfreq,
                                        double fmin = 0.0,
                                        double fmax = -1.0,
                                        int nFft = 256,
                                        double overlap = 0.5);

    //=========================================================================================================
    /**
     * Compute CSD using Morlet wavelet convolution, scaled like mne.time_frequency.csd_array_morlet.
     *
     * @param[in] matData       Data matrix (n_channels × n_samples).
     * @param[in] sfreq         Sampling frequency in Hz.
     * @param[in] frequencies   Target frequencies in Hz.
     * @param[in] nCycles       Number of cycles in the Morlet wavelet (default 7).
     * @return                  The CrossSpectralDensity with one CSD matrix per target frequency.
     */
    static CrossSpectralDensity morlet(const Eigen::MatrixXd& matData,
                                       double sfreq,
                                       const Eigen::RowVectorXd& frequencies,
                                       int nCycles = 7);

    //=========================================================================================================
    // Results of multitaper(), fourier() and morlet()

    Eigen::MatrixXcd matCsd;                 ///< n_channels × n_channels mean CSD across selected frequencies
    std::vector<Eigen::MatrixXcd> csdByFreq; ///< One n_ch × n_ch CSD matrix per selected frequency bin
    Eigen::RowVectorXd vecFreqs;             ///< Frequency axis (Hz) for csdByFreq entries (the mean of each bin of frequencyBins)

    //=========================================================================================================
    // What MNE-Python's CrossSpectralDensity keeps with the matrices, read and written by read_csd() and write_csd()
    // (tfr_io.h)

    std::vector<std::string> chNames;               ///< The channel of each row and column. @since 3.0.0
    std::vector<std::vector<double>> frequencyBins; ///< The frequencies summarised by each entry of csdByFreq (csd.mean()); empty when each entry is one frequency. @since 3.0.0
    std::optional<double> tmin;                     ///< Start of the data in seconds; none when not known. @since 3.0.0
    std::optional<double> tmax;                     ///< End of the data in seconds; none when not known. @since 3.0.0
    int nFft = 0;                                   ///< Length of the FFT. @since 3.0.0
    std::vector<Projection> projs;                  ///< The SSP projectors of the data. @since 3.0.0
};

} // namespace mne

#endif // DSP_CROSS_SPECTRAL_DENSITY_H
