//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     eigen.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Opt-in zero-copy maps using the consumer's Eigen headers.
 */

#ifndef INTEROP_EIGEN_H
#define INTEROP_EIGEN_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/math/matrix.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace mne::interop
{
/**
 * Borrow contiguous column-major storage without assuming alignment. The owner must outlive the map.
 *
 * @param[in] view Typed CPU buffer in column-major order.
 * @return An unaligned map with the same mutability as the view.
 * @since 3.0.0
 */
template<typename T>
[[nodiscard]] auto to_eigen(MatrixView<T> view)
{
    using EigenStorage = Eigen::Matrix<std::remove_const_t<T>, Eigen::Dynamic, Eigen::Dynamic, Eigen::ColMajor>;
    using Map = Eigen::Map<std::conditional_t<std::is_const_v<T>, const EigenStorage, EigenStorage>>;
    if (!std::in_range<Eigen::Index>(view.extent(0)) || !std::in_range<Eigen::Index>(view.extent(1)) || !std::in_range<Eigen::Index>(view.size())) {
        throw std::length_error("Matrix dimensions exceed the Eigen index range");
    }
    return Map(view.data_handle(), static_cast<Eigen::Index>(view.extent(0)), static_cast<Eigen::Index>(view.extent(1)));
}

/**
 * Borrow a dense lvalue. Refuse strided or row-major layouts rather than silently copying or transposing.
 *
 * @param[in] matrix A contiguous column-major matrix or map.
 * @return A view valid while the original storage remains valid.
 * @since 3.0.0
 */
template<typename Dense>
requires requires(Dense& matrix)
{
    matrix.data();
    matrix.innerStride();
    matrix.outerStride();
}
[[nodiscard]] auto from_eigen(Dense& matrix)
{
    using T = std::remove_pointer_t<decltype(matrix.data())>;
    if (Dense::IsRowMajor || matrix.innerStride() != 1 || (matrix.cols() > 1 && matrix.outerStride() != matrix.rows())) {
        throw std::invalid_argument("MatrixView requires contiguous column-major storage");
    }
    return MatrixView<T>(matrix.data(), static_cast<std::size_t>(matrix.rows()), static_cast<std::size_t>(matrix.cols()));
}

/**
 * Borrow validated CSC arrays without granting write access to structural indices.
 *
 * @param[in] matrix Owning sparse matrix.
 * @return A read-only sparse map sharing all three buffers.
 * @since 3.0.0
 */
template<typename T>
[[nodiscard]] auto to_eigen(const SparseMatrix<T>& matrix)
{
    using Map = Eigen::Map<const Eigen::SparseMatrix<T, Eigen::ColMajor, int>>;
    return Map(static_cast<Eigen::Index>(matrix.extent(0)), static_cast<Eigen::Index>(matrix.extent(1)), static_cast<Eigen::Index>(matrix.values().size()),
               matrix.outer_starts().data(), matrix.inner_indices().data(), matrix.values().data());
}

template<typename T>
void to_eigen(const SparseMatrix<T>&&) = delete;
} // namespace mne::interop

#endif // INTEROP_EIGEN_H
