//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     noise_covariance.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     January 2017
 * @brief    The noise covariance of a dipole fit, prepared on a @ref mne::Covariance as MNE-C did.
 *
 * The dipole fit (MNE-C @c dipole_fit_setup.c) picks its channels from the noise covariance without
 * the MEG-EEG cross terms, regularises each channel type by a fraction of its average variance,
 * estimates the rank on a covariance scaled per channel type and whitens with the eigenvectors in
 * MNE-C's single precision. These functions do that on a @ref mne::Covariance (MNE-C
 * @c mne_pick_chs_cov_omit, @c mne_classify_channels_cov, @c mne_regularize_cov,
 * @c mne_revert_to_diag_cov, @c mne_proj_op_apply_cov, @c mne_decompose_eigen_cov and
 * @c mne_add_inv_cov).
 */

#ifndef INV_NOISE_COVARIANCE_H
#define INV_NOISE_COVARIANCE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/inv/inv_global.h>
#include <mne/core/channel_info.h>
#include <mne/core/covariance.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <optional>
#include <span>
#include <string>

//=============================================================================================================
// DEFINE NAMESPACE mne::detail
//=============================================================================================================

namespace mne::detail
{

//=============================================================================================================
/**
 * Picks channels from a noise covariance in the order of @p names, as MNE-C's @c mne_pick_chs_cov_omit.
 *
 * The bad channels, projections, degrees of freedom and channel classes go along; a precomputed
 * eigen decomposition does not.
 *
 * @param[in] cov            The covariance, full or diagonal.
 * @param[in] names          The channels to pick.
 * @param[in] omit_meg_eeg   Zero the covariances between MEG and EEG channels.
 * @param[in] chs            One channel per name in @p names, to tell MEG from EEG; when empty, names
 *                           starting with "MEG" are MEG channels.
 *
 * @return The picked covariance, or nullopt if a channel is missing.
 *
 * @since 3.0.0
 */
INVSHARED_EXPORT std::optional<mne::Covariance> pick_noise_cov(const mne::Covariance& cov,
                                                               std::span<const std::string> names,
                                                               bool omit_meg_eeg,
                                                               std::span<const mne::ChannelInfo> chs = {});

//=============================================================================================================
/**
 * Classifies the channels of a noise covariance as magnetometers, gradiometers or EEG into its
 * @c chClass (@c FIFFV_MNE_COV_CH_*), as MNE-C's @c mne_classify_channels_cov.
 *
 * @param[in, out] cov   The covariance.
 * @param[in]      chs   The channels; a covariance channel missing here is of unknown type.
 *
 * @return false if @p chs is empty.
 *
 * @since 3.0.0
 */
INVSHARED_EXPORT bool classify_noise_channels(mne::Covariance& cov, std::span<const mne::ChannelInfo> chs);

//=============================================================================================================
/**
 * Adds to the variance of each classified channel a fraction of the average variance of its type, as
 * MNE-C's @c mne_regularize_cov (the averages in single precision). A diagonal or unclassified
 * covariance stays as it is.
 *
 * @param[in, out] cov    The covariance.
 * @param[in]      regs   The fractions for magnetometers, gradiometers and EEG.
 *
 * @since 3.0.0
 */
INVSHARED_EXPORT void regularize_noise_cov(mne::Covariance& cov, const Eigen::Vector3f& regs);

//=============================================================================================================
/**
 * Keeps only the variances of a full covariance and drops its eigen decomposition, as MNE-C's
 * @c mne_revert_to_diag_cov.
 *
 * @param[in, out] cov   The covariance.
 *
 * @since 3.0.0
 */
INVSHARED_EXPORT void revert_noise_cov_to_diag(mne::Covariance& cov);

//=============================================================================================================
/**
 * Projects a noise covariance from both sides, C' = P C P^T, as MNE-C's @c mne_proj_op_apply_cov; a
 * diagonal covariance keeps only the projected variances.
 *
 * @param[in, out] cov    The covariance.
 * @param[in]      proj   The projector P, one row and column per channel of @p cov.
 *
 * @return false if @p proj does not match the covariance.
 *
 * @since 3.0.0
 */
INVSHARED_EXPORT bool project_noise_cov(mne::Covariance& cov, const Eigen::MatrixXd& proj);

//=============================================================================================================
/**
 * Decomposes a full noise covariance into its eigenvalues @c eig (ascending) and eigenvectors
 * @c eigvec (one per row, in MNE-C's single precision), as MNE-C's @c mne_decompose_eigen_cov: the
 * rank is estimated on the covariance scaled to unit average variance per channel type, the
 * components below it are set to zero, and the covariance is rebuilt from the kept ones. A
 * decomposition read with the covariance is kept; a diagonal covariance needs none.
 *
 * @param[in, out] cov        The covariance, classified with classify_noise_channels().
 * @param[in]      use_rank   If positive and below the estimated rank, the rank to keep.
 *
 * @return false if a full covariance is not classified.
 *
 * @since 3.0.0
 */
INVSHARED_EXPORT bool decompose_noise_cov(mne::Covariance& cov, int use_rank = -1);

//=============================================================================================================
/**
 * The whitener of a decomposed noise covariance, as MNE-C's @c mne_add_inv_cov and
 * @c mne_whiten_data: for a full covariance one row per eigenvector scaled by the inverse square
 * root of its eigenvalue, for a diagonal one the inverse standard deviations; components with a
 * non-positive variance are zero.
 *
 * @param[in] cov   The covariance, decomposed with decompose_noise_cov() if it is full.
 *
 * @return The whitener, one column per channel, or an empty matrix if a full covariance is not decomposed.
 *
 * @since 3.0.0
 */
INVSHARED_EXPORT Eigen::MatrixXd noise_whitener(const mne::Covariance& cov);

} // namespace mne::detail

#endif // INV_NOISE_COVARIANCE_H
