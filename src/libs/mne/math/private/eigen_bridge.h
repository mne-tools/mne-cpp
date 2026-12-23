//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     eigen_bridge.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Implementation-only maps for the current solver backend. Never included in installed headers.
 */

#ifndef MATH_EIGEN_BRIDGE_H
#define MATH_EIGEN_BRIDGE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/math/interop/eigen.h>

namespace mne::detail
{
template<typename T>
[[nodiscard]] auto as_eigen(MatrixView<T> view)
{
    return interop::to_eigen(view);
}

template<typename T>
[[nodiscard]] auto as_eigen(const SparseMatrix<T>& matrix)
{
    return interop::to_eigen(matrix);
}

template<typename T>
void as_eigen(const SparseMatrix<T>&&) = delete;
} // namespace mne::detail

#endif // MATH_EIGEN_BRIDGE_H
