//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fir_design.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    FIR design primitives as scipy.signal and MNE-Python compute them: windows, firwin, firwin2, MNE-Python's
 *           firwin design of piecewise-constant gains, the Parks-McClellan (Remez) exchange algorithm and the
 *           homomorphic minimum-phase conversion.
 *
 * | Function | Python |
 * |---|---|
 * | fir_window() | scipy.signal.get_window(window, length, fftbins=False) for "hamming", "hann", "blackman", ("kaiser", beta) |
 * | firwin() | scipy.signal.firwin(taps, cutoff, window=..., pass_zero=True, fs=2) |
 * | firwin_steps() | mne.filter._firwin_design (fir_design="firwin" of mne.filter.create_filter) |
 * | firwin2() | scipy.signal.firwin2(taps, freq, gain, window=..., fs=2) |
 * | remez() | scipy.signal.remez(taps, bands, desired, weight=..., fs=..., maxiter=..., grid_density=...) |
 * | minimum_phase() | scipy.signal.minimum_phase(h, method="homomorphic", n_fft=..., half=...) |
 * | kaiser_beta() | scipy.signal.kaiser_beta(attenuation) |
 * | window_length_factor() | mne.filter._length_factors, and Kaiser's formula for the Kaiser window |
 *
 * References: A. V. Oppenheim and R. W. Schafer, Discrete-Time Signal Processing, 3rd ed., Pearson 2010, ch. 7
 * (windows, Kaiser's formulas, Parks-McClellan) and ch. 13 (minimum phase by the complex cepstrum); E. C. Ifeachor
 * and B. W. Jervis, Digital Signal Processing, 2nd ed., Prentice Hall 2002, table 7.7 (transition widths of the
 * windows); J. H. McClellan, T. W. Parks and L. R. Rabiner, A computer program for designing optimum FIR linear
 * phase digital filters, IEEE Trans. Audio Electroacoust. 21 (1973) 506-526.
 *
 * The usage example is the fir_design_usage snippet of ex_dsp_filter, shown with FilterDesign.
 */

#ifndef DSP_FIR_DESIGN_H
#define DSP_FIR_DESIGN_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/error.h>
#include <mne/dsp/dsp_global.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The window of a windowed FIR design (fir_window of MNE-Python, the window of scipy.signal.firwin).
 *
 * @since 3.0.0
 */
enum class FilterWindow
{
    Hamming,  /**< 0.54 + 0.46 cos: 0.0194 dB pass-band ripple, 53 dB stop-band attenuation (MNE-Python's default). */
    Hann,     /**< 0.5 + 0.5 cos: 0.0546 dB ripple, 44 dB attenuation. */
    Blackman, /**< 0.42 + 0.5 cos + 0.08 cos 2: 0.0017 dB ripple, 74 dB attenuation. */
    Kaiser    /**< I0(beta sqrt(1 - x^2)) / I0(beta): the attenuation set by beta (Kaiser 1974). */
};

/**
 * @param[in] window   The window.
 * @return The name of @p window as MNE-Python and scipy spell it: "hamming", "hann", "blackman", "kaiser".
 * @since 3.0.0
 */
DSPSHARED_EXPORT std::string_view filter_window_name(FilterWindow window);

/**
 * @return The window, symmetric (scipy.signal.get_window(..., fftbins=False)): Hamming, Hann and Blackman as scipy's
 *         general_cosine, Kaiser as I0(beta sqrt(1 - ((n - a) / a)^2)) / I0(beta) with a = (length - 1) / 2.
 *
 * @param[in] window    The window.
 * @param[in] length    Its length; 1 gives a single one.
 * @param[in] beta      The shape parameter of the Kaiser window; ignored by the others.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Eigen::RowVectorXd fir_window(FilterWindow window, Eigen::Index length, double beta = 0.0);

/**
 * @return The beta of a Kaiser window for a stop-band attenuation of @p attenuation dB, as scipy.signal.kaiser_beta:
 *         0.1102 (A - 8.7) above 50 dB, 0.5842 (A - 21)^0.4 + 0.07886 (A - 21) from 21 to 50 dB, 0 below.
 *
 * @param[in] attenuation   The attenuation A in dB.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT double kaiser_beta(double attenuation);

/**
 * @return The stop-band attenuation in dB a Kaiser window of shape @p beta gives: kaiser_beta() inverted (21 dB for
 *         beta 0, the rectangular window).
 *
 * @param[in] beta   The shape parameter, at least 0.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT double kaiser_attenuation(double beta);

/**
 * @return The length factor of the window, the taps times the transition width over the sampling frequency:
 *         MNE-Python's _length_factors (Hann 3.1, Hamming 3.3, Blackman 5.0) and for the Kaiser window Kaiser's
 *         (A - 7.95) / 14.36 with A = kaiser_attenuation(beta) (Ifeachor and Jervis, table 7.7).
 *
 * @param[in] window    The window.
 * @param[in] beta      The shape parameter of the Kaiser window.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT double window_length_factor(FilterWindow window, double beta = 0.0);

/**
 * @return The nominal stop-band attenuation of the window in dB, as MNE-Python reports it (Hann 44, Hamming 53,
 *         Blackman 74; Kaiser kaiser_attenuation(beta)).
 *
 * @param[in] window    The window.
 * @param[in] beta      The shape parameter of the Kaiser window.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT double window_attenuation(FilterWindow window, double beta = 0.0);

/**
 * @return The windowed-sinc low-pass of scipy.signal.firwin(taps, cutoff, window, pass_zero=True, fs=2): the ideal
 *         impulse response cutoff sinc(cutoff m) times the window, scaled to unit gain at 0 Hz.
 *
 * @param[in] taps      The number of taps, at least 1.
 * @param[in] cutoff    The cutoff relative to Nyquist, in (0, 1).
 * @param[in] window    The window.
 * @param[in] beta      The shape parameter of the Kaiser window.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Eigen::RowVectorXd firwin(Eigen::Index taps, double cutoff, FilterWindow window, double beta = 0.0);

/**
 * The design "firwin" of mne.filter.create_filter (mne.filter._firwin_design): a gain of 0 or 1 between frequency
 * points; every step of the gain is a centred firwin low-pass whose length suits its transition,
 * round(window_length_factor() / transition) taps (made odd), added or subtracted.
 *
 * @param[in] taps      The odd number of taps of the result.
 * @param[in] freq      Increasing frequencies relative to Nyquist from 0 to 1.
 * @param[in] gain      The gain, 0 or 1, at each frequency.
 * @param[in] window    The window.
 * @param[in] beta      The shape parameter of the Kaiser window.
 *
 * @return The impulse response, or InvalidArgument if @p taps is even or too short for a transition (the
 *         ValueError of MNE-Python).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<Eigen::RowVectorXd> firwin_steps(Eigen::Index taps, const std::vector<double>& freq, const std::vector<double>& gain,
                                                           FilterWindow window, double beta = 0.0);

/**
 * The frequency-sampling design of scipy.signal.firwin2(taps, freq, gain, window=..., fs=2): the gain linearly
 * interpolated on 1 + 2^ceil(log2 taps) frequencies, given the linear phase of a centred filter, transformed back
 * and windowed. Repeated frequencies (a jump) are moved apart by eps, as scipy does.
 *
 * @param[in] taps      The number of taps; an even number needs gain 0 at Nyquist.
 * @param[in] freq      Increasing frequencies relative to Nyquist from 0 to 1.
 * @param[in] gain      The gain at each frequency.
 * @param[in] window    The window.
 * @param[in] beta      The shape parameter of the Kaiser window.
 *
 * @return The impulse response, or InvalidArgument for frequencies that do not run from 0 to 1 or an even
 *         length with gain at Nyquist.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<Eigen::RowVectorXd> firwin2(Eigen::Index taps, const std::vector<double>& freq, const std::vector<double>& gain,
                                                      FilterWindow window, double beta = 0.0);

/**
 * The equiripple (minimax) linear-phase FIR filter of the Parks-McClellan algorithm, as scipy.signal.remez(taps,
 * bands, desired, weight, fs=fs, maxiter=maxiter, grid_density=grid_density) with type "bandpass": the Remez exchange
 * on a dense grid of (taps + 1) / 2 * grid_density points; a port of scipy's C code (after McClellan, Parks and
 * Rabiner 1973).
 *
 * @param[in] taps           The number of taps, at least 2.
 * @param[in] bands          Increasing band edges in Hz, two per band, from 0 to at most fs / 2.
 * @param[in] desired        The gain in each band.
 * @param[in] weight         The weight of the error in each band.
 * @param[in] fs             The sampling frequency in Hz.
 * @param[in] maxiter        The most exchanges (scipy's 25). Like scipy, the coefficients of the last exchange are
 *                           returned when it is reached.
 * @param[in] grid_density   The density of the grid (scipy's 16).
 *
 * @return The impulse response, or InvalidArgument when the exchange does not converge ("Failure to converge", the
 *         deviation stopped growing) or the bands are too narrow for the grid.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<Eigen::RowVectorXd> remez(int taps, const std::vector<double>& bands, const std::vector<double>& desired,
                                                    const std::vector<double>& weight, double fs = 1.0, int maxiter = 25, int grid_density = 16);

/**
 * The minimum-phase FIR filter of scipy.signal.minimum_phase(h, method="homomorphic", n_fft, half): the real cepstrum
 * of log |H| (lifted by 1e-7 of its smallest positive value) folded onto the positive quefrencies (Oppenheim and
 * Schafer, eq. 13.42b) and transformed back.
 *
 * @param[in] h       A symmetric (linear-phase) impulse response of at least 3 taps.
 * @param[in] half    true: the magnitude is the square root of |H| and the result has (taps + 1) / 2 taps (scipy's
 *                    default, MNE-Python's phase "minimum-half" from 2 N - 1 taps); false: the magnitude is |H| and
 *                    the length is kept (MNE-Python's phase "minimum").
 * @param[in] n_fft   The transform length; 0 for scipy's 2^ceil(log2(2 (taps - 1) / 0.01)).
 *
 * @return The minimum-phase impulse response.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Eigen::RowVectorXd minimum_phase(const Eigen::RowVectorXd& h, bool half = true, Eigen::Index n_fft = 0);

} // namespace mne

#endif // DSP_FIR_DESIGN_H
