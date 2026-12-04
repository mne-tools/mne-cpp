//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     rank_one_update.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Rank-one updates of symmetric matrices, their Cholesky factors and their inverses, without allocating.
 *
 * Streaming estimators change a matrix by a few outer products per block: a covariance by the centred samples and
 * the shift of its mean, a whitener or a recursive least-squares filter by one sample. Refactoring or inverting the
 * matrix per block costs O(n^3) and allocates; these kernels apply the change in O(n^2) on storage the caller
 * allocated, so they run on a real-time thread (MNE_NONBLOCKING). Each equals the recomputation from scratch within
 * rounding: symmetric_rank_update() and symmetric_rank_one_update() add in a fixed order, the Cholesky and inverse
 * updates agree with Eigen's LLT and inverse of the updated matrix within about 1e-12 relative for well-conditioned
 * matrices.
 */

#ifndef DSP_RANK_ONE_UPDATE_H
#define DSP_RANK_ONE_UPDATE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/realtime.h>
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
 * Adds columns * columnsᵀ to the lower triangle of @p lower, one column at a time; the strictly upper triangle is
 * not touched. Unlike Eigen's rankUpdate() it allocates no blocking buffers, whatever the size.
 *
 * @param[in, out] lower   Square, as many rows as @p columns; its lower triangle is updated.
 * @param[in] columns      The vectors to add, rows by vectors.
 *
 * @snippet ex_dsp_streaming/main.cpp rank_one_update_usage
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT void symmetric_rank_update(Eigen::Ref<Eigen::MatrixXd> lower, const Eigen::Ref<const Eigen::MatrixXd>& columns) noexcept MNE_NONBLOCKING;

//=============================================================================================================
/**
 * Adds alpha * x * xᵀ to the lower triangle of @p lower; the strictly upper triangle is not touched.
 *
 * @param[in, out] lower   Square, as many rows as @p x.
 * @param[in] alpha        Scale of the outer product; negative subtracts.
 * @param[in] x            The vector.
 *
 * @snippet ex_dsp_streaming/main.cpp rank_one_update_usage
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT void symmetric_rank_one_update(Eigen::Ref<Eigen::MatrixXd> lower, double alpha, const Eigen::Ref<const Eigen::VectorXd>& x) noexcept MNE_NONBLOCKING;

//=============================================================================================================
/**
 * Turns the lower Cholesky factor L of A = L Lᵀ into the factor of A + sigma x xᵀ in place, in O(n^2) by plane
 * rotations (LINPACK dchud/dchdd). A downdate (sigma < 0) fails when the result would not be positive definite;
 * then @p factor is left partly updated and must be recomputed. The strictly upper triangle is not touched.
 *
 * @param[in, out] factor   Lower triangular with a positive diagonal.
 * @param[in, out] x        The vector, as many rows as @p factor; used as workspace and overwritten.
 * @param[in] sigma         Scale of the outer product: positive updates, negative downdates.
 *
 * @return false if the downdated matrix is not positive definite (or @p x has another size).
 *
 * @snippet ex_dsp_streaming/main.cpp rank_one_update_usage
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT bool cholesky_rank_one_update(Eigen::Ref<Eigen::MatrixXd> factor, Eigen::Ref<Eigen::VectorXd> x, double sigma) noexcept MNE_NONBLOCKING;

//=============================================================================================================
/**
 * Turns the inverse of a symmetric matrix A into the inverse of A + alpha u uᵀ in place, by the Sherman-Morrison
 * formula: A⁻¹ - alpha (A⁻¹u)(A⁻¹u)ᵀ / (1 + alpha uᵀA⁻¹u). Both triangles are updated.
 *
 * @param[in, out] inverse   The symmetric inverse of A.
 * @param[in] alpha          Scale of the outer product.
 * @param[in] u              The vector, as many rows as @p inverse.
 * @param[out] work          Workspace of as many rows as @p inverse; receives A⁻¹u.
 *
 * @return false, with @p inverse unchanged, if A + alpha u uᵀ is singular (1 + alpha uᵀA⁻¹u is zero) or a size
 *         does not match.
 *
 * @snippet ex_dsp_streaming/main.cpp rank_one_update_usage
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT bool inverse_rank_one_update(Eigen::Ref<Eigen::MatrixXd> inverse, double alpha, const Eigen::Ref<const Eigen::VectorXd>& u,
                                              Eigen::Ref<Eigen::VectorXd> work) noexcept MNE_NONBLOCKING;

} // namespace mne

#endif // DSP_RANK_ONE_UPDATE_H
