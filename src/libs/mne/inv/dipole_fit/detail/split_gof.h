//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     split_gof.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Each dipole's share of the goodness of fit of dipoles fitted together, as MNE-Python's _split_gof.
 */

#ifndef INV_SPLIT_GOF_H
#define INV_SPLIT_GOF_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/inv/inv_global.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// DEFINE NAMESPACE mne::detail
//=============================================================================================================

namespace mne::detail
{

//=============================================================================================================
/**
 * Each column's share of the variance of @p data that @p gain @p x explains, at every time, %, as MNE-Python's
 * _split_gof (mne/inverse_sparse/mxne_inverse.py): the data and the residual in an orthonormal basis of the gain,
 * weighted by the columns' parts in it. The shares add up to the goodness of fit of all columns together.
 *
 * @param[in] data   The (whitened) data, channels x times.
 * @param[in] x      The amplitudes of the columns, columns x times.
 * @param[in] gain   The (whitened) gain, channels x columns.
 *
 * @return The shares, columns x times, %.
 *
 * @since 3.0.0
 */
INVSHARED_EXPORT Eigen::MatrixXd split_gof(const Eigen::MatrixXd& data, const Eigen::MatrixXd& x, const Eigen::MatrixXd& gain);

} // namespace mne::detail

#endif // INV_SPLIT_GOF_H
