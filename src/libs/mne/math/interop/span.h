//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     span.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Borrow external typed CPU buffers with checked column-major shape and strides.
 */

#ifndef INTEROP_SPAN_H
#define INTEROP_SPAN_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/math/matrix.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <optional>
#include <span>

namespace mne::interop
{
/**
 * Borrow the logical matrix from a CPU buffer. Strides are in elements, not bytes. The caller checks dtype and
 * device and keeps the allocation alive. No implicit transposition, device transfer, packing or copying.
 *
 * @param[in] storage Borrowed span of elements.
 * @param[in] rows Logical row count.
 * @param[in] columns Logical column count.
 * @param[in] row_stride Distance between consecutive rows in elements.
 * @param[in] column_stride Distance between consecutive columns in elements.
 * @return A view or nullopt for incompatible strides or insufficient storage.
 * @since 3.0.0
 */
template<typename T, std::size_t Extent>
[[nodiscard]] constexpr std::optional<MatrixView<T>> from_span(std::span<T, Extent> storage, std::size_t rows, std::size_t columns,
                                                               std::size_t row_stride, std::size_t column_stride) noexcept
{
    if (rows && columns && ((rows > 1 && row_stride != 1) || (columns > 1 && column_stride != rows) || columns > storage.size() / rows)) {
        return std::nullopt;
    }
    return MatrixView<T>(storage.data(), rows, columns);
}
} // namespace mne::interop

#endif // INTEROP_SPAN_H
