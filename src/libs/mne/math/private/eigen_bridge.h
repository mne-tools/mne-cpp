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

#include <mne/math/matrix.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <stdexcept>
#include <type_traits>
#include <utility>

namespace mne::detail
{
template<typename T>
[[nodiscard]] auto as_eigen(MatrixView<T> view)
{
    using Storage = Eigen::Matrix<std::remove_const_t<T>, Eigen::Dynamic, Eigen::Dynamic, Eigen::ColMajor>;
    using Map = Eigen::Map<std::conditional_t<std::is_const_v<T>, const Storage, Storage>>;
    if (!std::in_range<Eigen::Index>(view.extent(0)) || !std::in_range<Eigen::Index>(view.extent(1)) || !std::in_range<Eigen::Index>(view.size())) {
        throw std::length_error("Matrix dimensions exceed the backend index range");
    }
    return Map(view.data_handle(), static_cast<Eigen::Index>(view.extent(0)), static_cast<Eigen::Index>(view.extent(1)));
}
} // namespace mne::detail

#endif // MATH_EIGEN_BRIDGE_H
