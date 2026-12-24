//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     linalg_kernels.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Backend-neutral dense kernels and offline factorizations on caller-owned column-major buffers.
 *
 * Output buffers must not overlap other arguments. Operations returning bool reject invalid shapes without
 * writing to the outputs. Only the functions marked MNE_NONBLOCKING are suitable for processing callbacks.
 */

#ifndef MATH_LINALG_KERNELS_H
#define MATH_LINALG_KERNELS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "matrix.h"
#include <mne/base/realtime.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <type_traits>

namespace mne::linalg
{
/** Real spectrum type of a real or complex matrix. @since 3.0.0 */
template<ArithmeticScalar T>
using Real = std::conditional_t<std::same_as<T, float>, float, double>;

/** Selected triangle of a symmetric or triangular matrix. @since 3.0.0 */
enum class Triangle
{
    Lower,
    Upper
};
/** A unit diagonal is not read from storage. @since 3.0.0 */
enum class Diagonal
{
    Explicit,
    Unit
};
inline constexpr Triangle lower_triangle = Triangle::Lower;
inline constexpr Triangle upper_triangle = Triangle::Upper;
inline constexpr Diagonal explicit_diagonal = Diagonal::Explicit;
inline constexpr Diagonal implicit_unit_diagonal = Diagonal::Unit;

/**
 * Overwrite C with A times B.
 *
 * @param[in] a Left factor, m by k.
 * @param[in] b Right factor, k by n.
 * @param[out] c Product, m by n.
 * @return False for incompatible dimensions, true on success.
 * @since 3.0.0
 */
template<ArithmeticScalar T>
[[nodiscard]] MATHSHARED_EXPORT bool matrix_product(std::type_identity_t<MatrixView<const T>> a, std::type_identity_t<MatrixView<const T>> b, MatrixView<T> c) noexcept MNE_NONBLOCKING;

/**
 * Overwrite y with A times x.
 *
 * @param[in] a Linear map, m by n.
 * @param[in] x Input vector of length n.
 * @param[out] y Product of length m.
 * @return False for incompatible dimensions, true on success.
 * @since 3.0.0
 */
template<ArithmeticScalar T>
[[nodiscard]] MATHSHARED_EXPORT bool matrix_vector_product(std::type_identity_t<MatrixView<const T>> a, std::type_identity_t<VectorView<const T>> x, VectorView<T> y) noexcept MNE_NONBLOCKING;

/**
 * Add alpha A A-transpose to just the selected triangle of C. No complex conjugation.
 *
 * @param[in] alpha Scale applied to the update.
 * @param[in] a Factor, n by k.
 * @param[in,out] c Square accumulator of order n.
 * @param[in] triangle The only half of c to update, including the diagonal.
 * @return False for incompatible dimensions, true on success.
 * @since 3.0.0
 */
template<ArithmeticScalar T>
[[nodiscard]] MATHSHARED_EXPORT bool symmetric_matrix_rank_k_update(std::type_identity_t<T> alpha, std::type_identity_t<MatrixView<const T>> a, MatrixView<T> c, Triangle triangle) noexcept MNE_NONBLOCKING;

/**
 * Non-conjugated inner product. Requires vectors of equal length.
 *
 * @param[in] x First factor.
 * @param[in] y Second factor of the same length.
 * @return Sum of pairwise products, zero for empty vectors.
 * @since 3.0.0
 */
template<ArithmeticScalar T>
[[nodiscard]] MATHSHARED_EXPORT T dot(VectorView<const T> x, VectorView<const T> y) noexcept MNE_NONBLOCKING;

template<typename X, typename Y>
requires(std::same_as<std::remove_const_t<X>, std::remove_const_t<Y>> && (!std::is_const_v<X> || !std::is_const_v<Y>))
    [[nodiscard]] auto dot(VectorView<X> x, VectorView<Y> y) noexcept MNE_NONBLOCKING
{
    using T = std::remove_const_t<X>;
    return dot(VectorView<const T>(x), VectorView<const T>(y));
}

/**
 * Solve A X = B; reject singular explicit diagonals before writing X.
 *
 * @param[in] a Triangular coefficient matrix.
 * @param[in] triangle Stored half of a.
 * @param[in] diagonal Whether diagonal entries are stored or implicitly one.
 * @param[in] b Right-hand sides, one per column.
 * @param[out] x Solutions, the same shape as b.
 * @return False for incompatible shapes or a zero pivot, true on success.
 * @since 3.0.0
 */
template<ArithmeticScalar T>
[[nodiscard]] MATHSHARED_EXPORT bool triangular_matrix_matrix_left_solve(std::type_identity_t<MatrixView<const T>> a, Triangle triangle, Diagonal diagonal,
                                                                         std::type_identity_t<MatrixView<const T>> b, MatrixView<T> x) noexcept MNE_NONBLOCKING;

/**
 * Thin SVD of m by n A: U(m,k), descending S(k), Vt(k,n), k=min(m,n). Vt is the adjoint for complex data.
 *
 * @param[in] a Finite, nonempty input matrix.
 * @param[out] u Left singular vectors in columns.
 * @param[out] s Nonnegative singular values in descending order.
 * @param[out] vt Adjoint of the right singular vectors.
 * @return False on invalid input, mismatched storage or solver failure; true on success.
 * @since 3.0.0
 */
template<ArithmeticScalar T>
[[nodiscard]] MATHSHARED_EXPORT bool svd(std::type_identity_t<MatrixView<const T>> a, MatrixView<T> u, VectorView<Real<T>> s, MatrixView<T> vt);

/**
 * Ascending eigenvalues of Hermitian A, orthonormal eigenvectors in columns.
 *
 * @param[in] a Finite, nonempty Hermitian matrix.
 * @param[out] eigenvalues Ascending eigenvalues, one per row.
 * @param[out] eigenvectors Square matrix of corresponding column vectors.
 * @return False on invalid input, mismatched storage or solver failure; true on success.
 * @since 3.0.0
 */
template<ArithmeticScalar T>
[[nodiscard]] MATHSHARED_EXPORT bool eigh(std::type_identity_t<MatrixView<const T>> a, VectorView<Real<T>> eigenvalues, MatrixView<T> eigenvectors);

/**
 * A v = lambda B v for Hermitian A and positive definite Hermitian B. Columns are B-orthonormal.
 *
 * @param[in] a Finite, nonempty Hermitian matrix.
 * @param[in] b Positive definite metric of the same dimensions.
 * @param[out] eigenvalues Ascending eigenvalues, one per row.
 * @param[out] eigenvectors Square matrix of corresponding column vectors.
 * @return False on invalid input, mismatched storage or solver failure; true on success.
 * @since 3.0.0
 */
template<ArithmeticScalar T>
[[nodiscard]] MATHSHARED_EXPORT bool generalized_eigh(std::type_identity_t<MatrixView<const T>> a, std::type_identity_t<MatrixView<const T>> b,
                                                      VectorView<Real<T>> eigenvalues, MatrixView<T> eigenvectors);

/**
 * A = L L-adjoint, with zero upper triangle. Fails for non-positive-definite input.
 *
 * @param[in] a Hermitian positive definite matrix.
 * @param[out] l Lower triangular factor, the same shape as a.
 * @return False on invalid input, mismatched storage or solver failure; true on success.
 * @since 3.0.0
 */
template<ArithmeticScalar T>
[[nodiscard]] MATHSHARED_EXPORT bool cholesky(std::type_identity_t<MatrixView<const T>> a, MatrixView<T> l);
} // namespace mne::linalg

#endif // MATH_LINALG_KERNELS_H
