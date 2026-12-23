//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2018-2026 MNE-CPP Authors
 *
 * @file     multitaper.h
 * @author   Daniel Strohmeier <daniel.strohmeier@gmail.com>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     March 2018
 * @brief    Tapered FFT, power and cross-spectral density for real time series.
 *
 * Reference: Percival & Walden (1993), Spectral Analysis for Physical Applications, chapters 7–8.
 */

#ifndef MATH_MULTITAPER_H
#define MATH_MULTITAPER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "math_global.h"
#include "matrix.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <complex>
#include <string>
#include <utility>
#include <vector>

namespace mne
{

//=============================================================================================================
/**
 * @brief Tapered spectra and one-sided densities for MEG/EEG time series.
 *
 * Input rows are channels or tapers; columns are samples. Each output spectrum has one row per taper and
 * floor(iNfft / 2) + 1 columns in increasing frequency order. The FFT is unscaled and does not remove the mean.
 * Densities double positive frequencies except Nyquist (present only for even FFT lengths). Use unit-energy
 * tapers and the sampling frequency in Hz for densities per Hz. Invalid dimensions, sampling rates and weight norms give empty results.
 *
 * @snippet ex_math/main.cpp multitaper_psd
 */
class MATHSHARED_EXPORT Multitaper
{
public:
    Multitaper() = delete;

    //=========================================================================================================
    /**
     * Transform one signal with each taper.
     *
     * @param[in] vecData   Contiguous samples of one real signal.
     * @param[in] matTaper  One taper per row, as long as the signal.
     * @param[in] iNfft     FFT length, at least the number of samples; extra samples are zero.
     * @return Complex half spectrum of each tapered signal, in taper order.
     * @since 3.0.0
     */
    static Matrix<std::complex<double>> computeTaperedSpectraRow(VectorView<const double> vecData,
                                                                 MatrixView<const double> matTaper,
                                                                 int iNfft);

    //=========================================================================================================
    /**
     * Transform all channels with the same tapers.
     *
     * @param[in] matData      One real signal per row.
     * @param[in] matTaper     One taper per row, as long as each signal.
     * @param[in] iNfft        FFT length, at least the number of samples; extra samples are zero.
     * @param[in] bUseThreads  Distribute the channels across workers.
     * @return One taper-by-frequency matrix per channel, in input order.
     * @since 3.0.0
     */
    static std::vector<Matrix<std::complex<double>>> computeTaperedSpectraMatrix(MatrixView<const double> matData,
                                                                                 MatrixView<const double> matTaper,
                                                                                 int iNfft,
                                                                                 bool bUseThreads = true);

    //=========================================================================================================
    /**
     * Combine weighted spectra into a one-sided power spectral density.
     *
     * @param[in] matTapSpectrum  Taper-by-frequency half spectrum.
     * @param[in] vecTapWeights   One real weight per taper, with nonzero total squared weight.
     * @param[in] iNfft           Original FFT length.
     * @param[in] dSampFreq       Positive sampling frequency.
     * @return One-sided power spectral density, normalized by squared weight norm and sampling frequency.
     * @since 3.0.0
     */
    static Vector<double> psdFromTaperedSpectra(MatrixView<const std::complex<double>> matTapSpectrum,
                                                VectorView<const double> vecTapWeights,
                                                int iNfft,
                                                double dSampFreq = 1.0);

    //=========================================================================================================
    /**
     * Combine paired spectra into a one-sided cross-spectral density.
     *
     * @param[in] matSeed        Seed taper-by-frequency half spectrum.
     * @param[in] matTarget      Target half spectrum of the same shape.
     * @param[in] weightsSeed    Seed weights, one per taper, with nonzero norm.
     * @param[in] weightsTarget  Target weights, one per taper, with nonzero norm.
     * @param[in] iNfft          Original FFT length.
     * @param[in] dSampFreq      Positive sampling frequency.
     * @return One-sided cross-spectral density (seed times conjugate target), normalized by both weight
     *         norms and sampling frequency.
     * @since 3.0.0
     */
    static Vector<std::complex<double>> csdFromTaperedSpectra(MatrixView<const std::complex<double>> matSeed,
                                                              MatrixView<const std::complex<double>> matTarget,
                                                              VectorView<const double> weightsSeed,
                                                              VectorView<const double> weightsTarget,
                                                              int iNfft,
                                                              double dSampFreq = 1.0);

    //=========================================================================================================
    /**
     * Calculate the frequency grid of a real FFT.
     *
     * @param[in] iNfft      Positive FFT length.
     * @param[in] dSampFreq  Positive sampling frequency in Hz.
     * @return Non-negative frequencies in Hz, starting at DC and spaced by dSampFreq / iNfft.
     * @since 3.0.0
     */
    static Vector<double> calculateFFTFreqs(int iNfft, double dSampFreq);

    //=========================================================================================================
    /**
     * Generate a single Hann or rectangular taper.
     *
     * @param[in] iSignalLength  Number of samples.
     * @param[in] sWindowType    "ones" for a constant 1 / iSignalLength window, otherwise a symmetric,
     *                           unit-energy Hann window (at least three samples).
     * @return Single-row taper matrix and its unit weight, or an empty pair for an invalid length.
     * @since 3.0.0
     */
    static std::pair<Matrix<double>, Vector<double>> generateTapers(int iSignalLength,
                                                                    const std::string& sWindowType = "hanning");
};

} // namespace mne

#endif // MATH_MULTITAPER_H
