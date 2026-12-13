//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     signal_transforms.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Detrending, Savitzky-Golay smoothing and the Hilbert transform of rows of data, as mne.filter.detrend,
 *           Raw.savgol_filter and Raw.apply_hilbert.
 *
 * Adapted from mne/filter.py of MNE-Python and scipy.signal (detrend, savgol_filter, hilbert) (BSD-3-Clause).
 */

#ifndef DSP_SIGNAL_TRANSFORMS_H
#define DSP_SIGNAL_TRANSFORMS_H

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
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Removes the mean (@p order 0) or the least-squares line (@p order 1) of every row, as
 * mne.filter.detrend(x, order) (scipy.signal.detrend, type "constant" or "linear").
 *
 * @param[in] data    The data, one row per channel.
 * @param[in] order   0 or 1.
 *
 * @return The detrended data, or why not (another order).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<Eigen::MatrixXd> detrend(const Eigen::MatrixXd& data, int order = 1);

//=============================================================================================================
/**
 * Low-passes every row with a Savitzky-Golay filter as raw.savgol_filter(h_freq): scipy.signal.savgol_filter with
 * polyorder 5 and a window of round(sfreq / h_freq) rounded down to an even number plus one samples (mode
 * "interp": the samples within half a window of the ends from a polynomial fitted to the first and last window).
 *
 * @param[in] data     The data, one row per channel.
 * @param[in] sfreq    The sampling frequency in Hz.
 * @param[in] h_freq   The approximate cutoff in Hz, below sfreq / 2.
 *
 * @return The filtered data, or why not (h_freq at or above Nyquist, a row shorter than the window).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<Eigen::MatrixXd> savgol_filter(const Eigen::MatrixXd& data, double sfreq, double h_freq);

//=============================================================================================================
/**
 * The analytic signal of every row as raw.apply_hilbert(n_fft): scipy.signal.hilbert with the row zero-padded to
 * @p n_fft samples, cut back to the samples of the row.
 *
 * @param[in] data    The data, one row per channel.
 * @param[in] n_fft   The FFT length, at least the samples of a row; 0 for "auto", next_fast_len(samples).
 *
 * @return The analytic signal (the row plus i times its Hilbert transform), or why not (n_fft too short).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<Eigen::MatrixXcd> apply_hilbert(const Eigen::MatrixXd& data, Eigen::Index n_fft = 0);

//=============================================================================================================
/**
 * The amplitude envelope of every row as raw.apply_hilbert(n_fft, envelope=True): the magnitude of
 * apply_hilbert().
 *
 * @param[in] data    The data, one row per channel.
 * @param[in] n_fft   The FFT length; 0 for "auto".
 *
 * @return The envelope, or why not.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<Eigen::MatrixXd> hilbert_envelope(const Eigen::MatrixXd& data, Eigen::Index n_fft = 0);

//=============================================================================================================
/**
 * @param[in] target   A length.
 *
 * @return The smallest product of powers of 2, 3 and 5 at least @p target, as mne.filter.next_fast_len.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Eigen::Index next_fast_len(Eigen::Index target);

} // namespace mne

#endif // DSP_SIGNAL_TRANSFORMS_H
