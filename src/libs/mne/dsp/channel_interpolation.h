//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     channel_interpolation.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Bad EEG channels interpolated from the good ones by spherical splines, as inst.interpolate_bads.
 *
 * Adapted from mne/channels/interpolation.py of MNE-Python (BSD-3-Clause); Perrin, F., Pernier, J., Bertrand, O.
 * and Echallier, J. F. (1989). Spherical splines for scalp potential and current density mapping.
 * Electroencephalography and Clinical Neurophysiology 72(2), 184-187.
 */

#ifndef DSP_CHANNEL_INTERPOLATION_H
#define DSP_CHANNEL_INTERPOLATION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "dsp_global.h"
#include <mne/base/error.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class Info;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * The spherical-spline interpolation matrix of MNE-Python's _make_interpolation_matrix: the positions projected
 * on the unit sphere, the spline g(cos) = sum over n = 1 ... 50 of (2 n + 1) / (n^4 (n + 1)^4 4 pi) P_n(cos), the
 * matrix of the good positions regularised by @p alpha on its diagonal and bordered by ones, its pseudo-inverse.
 *
 * @param[in] pos_from   The positions to interpolate from (good sensors x 3), relative to the sphere's origin.
 * @param[in] pos_to     The positions to interpolate to (bad sensors x 3), relative to the same origin.
 * @param[in] alpha      The regularisation.
 *
 * @return The interpolation matrix (bad sensors x good sensors).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Eigen::MatrixXd make_interpolation_matrix(const Eigen::MatrixX3d& pos_from, const Eigen::MatrixX3d& pos_to, double alpha = 1e-5);

//=============================================================================================================
/**
 * Interpolates the bad EEG channels as inst.interpolate_bads(reset_bads, origin=origin, exclude=exclude) does for
 * EEG (method "spline"): every bad EEG channel from the good EEG channels not in @p exclude by
 * make_interpolation_matrix() about the origin, by default the sphere fitted to the head shape
 * (fit_sphere_to_headshape()). Bad MEG channels are not interpolated here (maxwell_filter() reconstructs them).
 *
 * @param[in, out] info         The measurement info (channel positions in the head frame, bads, digitization).
 * @param[in, out] data         The recording, one row per channel of @p info.
 * @param[in]      reset_bads   Whether the interpolated channels are removed from the bad channels.
 * @param[in]      origin       The origin of the sphere in the head frame (m); none for "auto".
 * @param[in]      exclude      EEG channels used neither as source nor as target.
 *
 * @return The channels interpolated, or why none (rows that are not the channels, no origin from the head
 *         shape, no good EEG channel).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<std::vector<std::string>> interpolate_bads(Info& info,
                                                                     Eigen::MatrixXd& data,
                                                                     bool reset_bads = true,
                                                                     const std::optional<Eigen::Vector3d>& origin = std::nullopt,
                                                                     const std::vector<std::string>& exclude = {});

} // namespace mne

#endif // DSP_CHANNEL_INTERPOLATION_H
