//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     music_dipoles.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Dipoles of evoked data found by RAP-MUSIC or TRAP-MUSIC on the sources of a forward solution, as
 *           mne.beamformer.rap_music and mne.beamformer.trap_music find them.
 *
 * @ref mne::fit_music_dipoles whitens the data and the gain matrix with the noise covariance, scans every source of
 * the forward solution for the largest subspace correlation with the signal subspace of the data, projects the
 * topography found out of both and scans again until it found as many dipoles as asked (Mosher & Leahy 1999); TRAP-MUSIC
 * truncates the signal subspace by one dimension after each dipole (Makela et al. 2018). The amplitudes of the dipoles
 * are fitted to the data by least squares and the variance they explain is split among them as MNE-Python splits it.
 */

#ifndef INV_MUSIC_DIPOLES_H
#define INV_MUSIC_DIPOLES_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/inv/inv_global.h>
#include <mne/base/error.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class Covariance;
class Evoked;
class Forward;

//=============================================================================================================
/**
 * @brief The scan of fit_music_dipoles().
 *
 * @since 3.0.0
 */
enum class MusicScan
{
    Rap, /**< RAP-MUSIC: the whole signal subspace in every scan (mne.beamformer.rap_music). */
    Trap /**< TRAP-MUSIC: the signal subspace truncated after every dipole (mne.beamformer.trap_music). */
};

//=============================================================================================================
/**
 * @brief One dipole fit_music_dipoles() found: a source of the forward solution with a fixed orientation and an
 * amplitude at every time.
 *
 * @snippet ex_inverse_rap_music/main.cpp music_dipoles_usage
 *
 * @since 3.0.0
 */
struct MusicDipole
{
    int source = -1;                                       /**< The source in the forward solution (0 to nsource - 1). */
    Eigen::Vector3d position = Eigen::Vector3d::Zero();    /**< Its position in the forward solution's coordinates (head), m. */
    Eigen::Vector3d orientation = Eigen::Vector3d::Zero(); /**< Its unit orientation, signed as the source normal (free: +z). */
    double correlation = 0.0;                              /**< The subspace correlation of the scan that found it. */
    Eigen::RowVectorXd amplitude;                          /**< Its amplitude at every time, Am, signed along the orientation. */
    Eigen::RowVectorXd gof;                                /**< Its share of the goodness of fit at every time, %. */
};

//=============================================================================================================
/**
 * @brief What fit_music_dipoles() found.
 *
 * @snippet ex_inverse_rap_music/main.cpp music_dipoles_usage
 *
 * @since 3.0.0
 */
struct MusicDipoles
{
    std::vector<MusicDipole> dipoles; /**< The dipoles in the order found. */
    StringList channels;              /**< The channels of the scan: of the forward solution, good in the data and the noise covariance. */
    Eigen::RowVectorXd times;         /**< The time of every sample, s. */
    double explained = 0.0;           /**< The variance of the whitened data the dipoles explain together, %. */
};

//=============================================================================================================
/**
 * Finds dipoles of evoked data with RAP-MUSIC or TRAP-MUSIC, as mne.beamformer.rap_music(evoked, forward, noise_cov,
 * n_dipoles) and mne.beamformer.trap_music do: the channels the forward solution, the data and the noise covariance
 * share (good ones) are whitened with the noise covariance (projections and rank as mne.cov.compute_whitener); the
 * eigenvectors of the n_dipoles largest eigenvalues of M M^T of the whitened data M span the signal subspace; each scan
 * takes the source of the largest subspace correlation of its (projected) gain columns with the (projected) signal
 * subspace, with the orientation of that correlation; the topographies found are projected out of the gain and the
 * signal subspace before the next scan, and TRAP-MUSIC keeps one dimension less of the signal subspace after every
 * scan. The amplitudes are the least-squares fit of the topographies to the whitened data; each dipole's goodness of
 * fit is its share of the explained variance (MNE-Python's _split_gof).
 *
 * Pick the channel types of the scan in @p fwd (Forward::pick_types()) and crop @p evoked to the time window before.
 * The scan of pairs of correlated dipoles on unwhitened streaming data, also with Powell's search on clustered
 * forward solutions, is RAPMUSIC and PowellRAPMUSIC; it has no counterpart in MNE-Python.
 *
 * @param[in] fwd           The forward solution: free or fixed orientations, not surface-oriented (as read).
 * @param[in] evoked        The evoked data.
 * @param[in] noise_cov     The noise covariance.
 * @param[in] n_dipoles     How many dipoles to find, at least 1 and fewer than channels.
 * @param[in] scan          RAP-MUSIC or TRAP-MUSIC.
 * @param[in] progress      Told how far the scans are, 0 to 1; returns false to cancel. Empty for none.
 *
 * @return The dipoles; ErrorCode::InvalidArgument for no shared channel, a surface-oriented forward solution or a
 *         number of dipoles out of range; ErrorCode::Cancelled when @p progress cancelled.
 *
 * @snippet ex_inverse_rap_music/main.cpp music_dipoles_usage
 *
 * @since 3.0.0
 */
INVSHARED_EXPORT Expected<MusicDipoles> fit_music_dipoles(const Forward& fwd, const Evoked& evoked, const Covariance& noise_cov, int n_dipoles,
                                                          MusicScan scan, const std::function<bool(double fraction)>& progress = {});

//=============================================================================================================
/**
 * @param[in] scan  A scan.
 *
 * @return Its name: "rap_music" or "trap_music".
 *
 * @since 3.0.0
 */
INVSHARED_EXPORT std::string_view music_scan_name(MusicScan scan) noexcept;

} // namespace mne

#endif // INV_MUSIC_DIPOLES_H
