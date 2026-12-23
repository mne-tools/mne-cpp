//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     matrix_view.h
 * @author   MNE-CPP Authors <info@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Borrowed numeric buffers and fixed geometry, with no linear algebra backend dependency.
 */

#ifndef MATH_MATRIX_VIEW_H
#define MATH_MATRIX_VIEW_H

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstddef>
#include <mdspan>
#include <span>

namespace mne
{

/** Borrowed contiguous columns. Element [r,c] lives at r + c * extent(0). The owner must outlive the view. @since 3.0.0 */
template<typename T>
using MatrixView = std::mdspan<T, std::dextents<std::size_t, 2>, std::layout_left>;

/** Borrowed unit-stride vector. @since 3.0.0 */
template<typename T>
using VectorView = std::span<T>;

/** Three Cartesian coordinates in x, y, z order. @since 3.0.0 */
template<typename T>
using Vec3 = std::array<T, 3>;

/** Column-major 3 by 3 linear map. @since 3.0.0 */
template<typename T>
using Mat3 = std::array<T, 9>;

/** Column-major 4 by 4 matrix. @since 3.0.0 */
template<typename T>
using Mat4 = std::array<T, 16>;

/** Homogeneous transform of column vectors, translation at indices 12, 13 and 14. @since 3.0.0 */
template<typename T>
using Transform3D = Mat4<T>;

} // namespace mne

#endif // MATH_MATRIX_VIEW_H
