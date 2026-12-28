//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inv_convenience.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Top-level convenience entry points that mirror MNE-Python's @c apply_inverse_* / @c compute_source_psd helpers.
 *
 * Free functions in this header glue together the lower-level mne_inv
 * classes so users can match the MNE-Python ergonomics:
 * @ref mne::apply_inverse_epochs applies a precomputed inverse operator
 * across an epoch list, @ref mne::apply_inverse_raw "apply_inverse_raw" streams raw data through
 * the kernel, @ref mne::estimate_snr "estimate_snr" returns the whitened-data SNR
 * trace from an evoked + inverse pair, @ref mne::compute_whitener "compute_whitener" produces the
 * diagonal whitener from a noise covariance, and
 * @ref mne::compute_source_psd "compute_source_psd" / @ref mne::compute_source_band_power "compute_source_band_power" run Welch-based
 * spectral analysis directly on @ref mne::SourceEstimate output. All
 * methods are headers-only orchestration on top of @ref mne::MinimumNorm
 * and the underlying FIFF / MNE primitives.
 *
 * @snippet ex_inv_api/main.cpp inv_sparse_usage
 */

#ifndef INV_CONVENIENCE_H
#define INV_CONVENIENCE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inv_global.h"
#include "source_estimate.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class InverseOperator;
class Forward;
}
namespace mne
{
class Evoked;
class Raw;
class Covariance;
class Info;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Apply inverse operator to each epoch in a list.
 *
 * For each epoch (data matrix), applies the minimum norm inverse and
 * returns a list of source estimates. This is the equivalent of
 * MNE-Python's mne.minimum_norm.apply_inverse_epochs().
 *
 * @param[in] epochs    List of epoch data matrices (n_channels x n_times each).
 * @param[in] inverse   Pre-computed inverse operator.
 * @param[in] lambda2   Regularization parameter (1/SNR^2).
 * @param[in] method    "MNE", "dSPM", or "sLORETA".
 * @param[in] tmin      Start time of each epoch (seconds).
 * @param[in] tstep     Time step (1/sfreq).
 * @param[in] pickNormal  If true, keep only the normal component.
 *
 * @return List of source estimates, one per epoch.
 */
INVSHARED_EXPORT std::vector<SourceEstimate> apply_inverse_epochs(
    const std::vector<Eigen::MatrixXd>& epochs,
    const mne::InverseOperator& inverse,
    float lambda2,
    std::string_view method = "dSPM",
    float tmin = 0.0f,
    float tstep = 0.001f,
    bool pickNormal = false);

//=============================================================================================================
/**
 * @brief Apply inverse operator to raw data.
 *
 * Reads the requested range and applies the inverse operator with nave = 1.
 * Equivalent of MNE-Python's mne.minimum_norm.apply_inverse_raw(), except
 * that @p from and @p to are absolute sample numbers and the source estimate
 * starts at @p from / sfreq (MNE-Python counts from the first sample).
 *
 * @param[in] raw       Raw data object.
 * @param[in] inverse   Pre-computed inverse operator.
 * @param[in] lambda2   Regularization parameter (1/SNR^2).
 * @param[in] method    "MNE", "dSPM", or "sLORETA".
 * @param[in] from      First sample to process (default: first_samp).
 * @param[in] to        Last sample to process (default: last_samp).
 * @param[in] pickNormal  If true, keep only the normal component.
 *
 * @return Source estimate spanning the requested time range.
 */
INVSHARED_EXPORT SourceEstimate apply_inverse_raw(
    const mne::Raw& raw,
    const mne::InverseOperator& inverse,
    float lambda2,
    std::string_view method = "dSPM",
    int from = -1,
    int to = -1,
    bool pickNormal = false);

//=============================================================================================================
/**
 * @brief Project a source estimate to the sensors, as mne.apply_forward.
 *
 * A free-orientation forward is first converted to fixed orientation along the (patch-averaged) cortical
 * normals. The source estimate rows are matched to forward columns by vertex number per hemisphere
 * (the hemispheres of SourceEstimate::row_hemispheres(): @c stc.nVerticesLh splits lh and rh, or, when it is
 * unknown, the vertex numbers restarting; before 3.0.0 an unknown split took every row for the left hemisphere); a
 * vertex the forward lacks is an error. A forward without
 * source spaces is used column by column. The evoked carries the forward's channels taken from @p info.
 *
 * @param[in] fwd    Forward solution; its channels must all be in @p info.
 * @param[in] stc    Source estimate with one row per source.
 * @param[in] info   Measurement info supplying the channel descriptions.
 *
 * @return Simulated evoked data, empty on error.
 */
INVSHARED_EXPORT mne::Evoked apply_forward(
    const mne::Forward& fwd,
    const SourceEstimate& stc,
    const mne::Info& info);

//=============================================================================================================
/**
 * @brief Estimate the SNR of evoked data as a function of time.
 *
 * Equivalent of MNE-Python's mne.minimum_norm.estimate_snr(): @c snr is the
 * global field power of the whitened data, @c snrEst the largest
 * regularization 1/sqrt(lambda2) whose prediction error passes a chi^2 test
 * at p = 0.001 (0 where @c snr <= 1).
 *
 * @param[in] evoked    Evoked data.
 * @param[in] inverse   Inverse operator.
 *
 * @return Pair of (snr, snrEst), one value per time point. Both are empty if channels required by the
 *         inverse operator are missing. Evoked rows may be in any order.
 */
INVSHARED_EXPORT std::pair<Eigen::VectorXd, Eigen::VectorXd> estimate_snr(
    const mne::Evoked& evoked,
    const mne::InverseOperator& inverse);

//=============================================================================================================
/**
 * @brief Compute whitening matrix from a noise covariance.
 *
 * Returns a whitening matrix W such that W * data has identity covariance.
 * Matches MNE-Python's mne.cov.compute_whitener().
 *
 * @param[in] noiseCov  Noise covariance matrix.
 * @param[in] rank      Desired rank (0 = auto from eigenvalues).
 *
 * @return Pair of (whitener matrix, effective rank).
 */
INVSHARED_EXPORT std::pair<Eigen::MatrixXd, int> compute_whitener(
    const mne::Covariance& noiseCov,
    int rank = 0);

//=============================================================================================================
/**
 * @brief Compute PSD for a source estimate using Welch's method.
 *
 * Takes a source estimate (n_sources x n_times) and computes the power
 * spectral density at each source vertex. Equivalent to
 * MNE-Python's mne.minimum_norm.compute_source_psd().
 *
 * @param[in] stc       Source estimate.
 * @param[in] sfreq     Sampling frequency (Hz).
 * @param[in] fmin      Minimum frequency of interest (Hz).
 * @param[in] fmax      Maximum frequency of interest (Hz).
 * @param[in] nFft      FFT length (0 = use data length).
 *
 * @return Pair of (PSD matrix [n_sources x n_freqs], frequency vector).
 */
INVSHARED_EXPORT std::pair<Eigen::MatrixXd, Eigen::VectorXd> compute_source_psd(
    const SourceEstimate& stc,
    float sfreq,
    float fmin = 0.0f,
    float fmax = -1.0f,
    int nFft = 0);

//=============================================================================================================
/**
 * @brief Compute band power for source estimate.
 *
 * Integrates source PSD within specified frequency bands.
 *
 * @param[in] stc       Source estimate.
 * @param[in] sfreq     Sampling frequency (Hz).
 * @param[in] bands     Map of band name -> (fmin, fmax) pairs.
 *
 * @return Map of band name -> power vector (n_sources).
 */
INVSHARED_EXPORT std::map<std::string, Eigen::VectorXd> compute_source_band_power(
    const SourceEstimate& stc,
    float sfreq,
    const std::map<std::string, std::pair<float, float>>& bands);

} // namespace mne

#endif // INV_CONVENIENCE_H
