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
 * allocated, so they run on a real-time thread (MNE_NONBLOCKING). Matrices are contiguous column-major views
 * (MatrixView), vectors are spans (VectorView). The operands must not overlap. The symmetric updates add in
 * column order; the Cholesky and inverse updates agree with recomputation within about 1e-12 relative for
 * well-conditioned matrices.
 */

#ifndef DSP_RANK_ONE_UPDATE_H
#define DSP_RANK_ONE_UPDATE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/realtime.h>
#include "dsp_global.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <mdspan>
#include <span>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Adds columns * columnsᵀ to the lower triangle of @p lower, one column at a time; the strictly upper triangle is
 * not touched. Incompatible dimensions leave @p lower unchanged.
 *
 * @param[in, out] lower   Square, as many rows as @p columns; its lower triangle is updated.
 * @param[in] columns      The vectors to add, rows by vectors.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT void symmetric_rank_update(std::mdspan<double, std::dextents<std::size_t, 2>, std::layout_left> lower,
                                            std::mdspan<const double, std::dextents<std::size_t, 2>, std::layout_left> columns) noexcept MNE_NONBLOCKING;

//=============================================================================================================
/**
 * Adds alpha * x * xᵀ to the lower triangle of @p lower; the strictly upper triangle is not touched.
 * Incompatible dimensions leave @p lower unchanged.
 *
 * @param[in, out] lower   Square, as many rows as @p x.
 * @param[in] alpha        Scale of the outer product; negative subtracts.
 * @param[in] x            The vector.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT void symmetric_rank_one_update(std::mdspan<double, std::dextents<std::size_t, 2>, std::layout_left> lower,
                                                double alpha, std::span<const double> x) noexcept MNE_NONBLOCKING;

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
 * @since 3.0.0
 */
DSPSHARED_EXPORT bool cholesky_rank_one_update(std::mdspan<double, std::dextents<std::size_t, 2>, std::layout_left> factor,
                                               std::span<double> x, double sigma) noexcept MNE_NONBLOCKING;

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
 * @since 3.0.0
 */
DSPSHARED_EXPORT bool inverse_rank_one_update(std::mdspan<double, std::dextents<std::size_t, 2>, std::layout_left> inverse,
                                              double alpha, std::span<const double> u, std::span<double> work) noexcept MNE_NONBLOCKING;

} // namespace mne

#endif // DSP_RANK_ONE_UPDATE_H
