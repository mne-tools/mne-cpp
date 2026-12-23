//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sparse_matrix.h
 * @author   MNE-CPP Authors <info@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Compressed sparse columns with checked, immutable structure.
 */

#ifndef MATH_SPARSE_MATRIX_H
#define MATH_SPARSE_MATRIX_H

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <limits>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace mne
{
/** Zero-based CSC. Each column has strictly increasing row indices. Only values may be edited. @since 3.0.0 */
template<typename T>
class SparseMatrix
{
public:
    /** The number of columns is outer_starts.size() - 1. Throws std::invalid_argument for invalid CSC. @since 3.0.0 */
    SparseMatrix(std::size_t rows, std::vector<T> values, std::vector<int> inner_indices, std::vector<int> outer_starts)
    : m_rows(rows)
    , m_values(std::move(values))
    , m_indices(std::move(inner_indices))
    , m_starts(std::move(outer_starts))
    {
        constexpr std::size_t limit = std::numeric_limits<int>::max();
        if (rows > limit || m_values.size() > limit || m_indices.size() != m_values.size() || m_starts.empty() ||
            m_starts.size() - 1 > limit || m_starts.front() != 0 || m_starts.back() != static_cast<int>(m_values.size())) {
            throw std::invalid_argument("Invalid CSC dimensions or buffer lengths");
        }
        std::size_t pos = 0;
        for (const int end : m_starts) {
            if (end < 0 || static_cast<std::size_t>(end) < pos || static_cast<std::size_t>(end) > m_values.size()) {
                throw std::invalid_argument("Invalid CSC column offset");
            }
            int previous = -1;
            while (pos < static_cast<std::size_t>(end)) {
                const int row = m_indices[pos++];
                if (row <= previous || static_cast<std::size_t>(row) >= rows) {
                    throw std::invalid_argument("Invalid or unordered CSC row index");
                }
                previous = row;
            }
        }
    }
    [[nodiscard]] std::size_t extent(std::size_t axis) const noexcept
    {
        return axis == 0 ? m_rows : (m_starts.empty() ? 0 : m_starts.size() - 1);
    }
    [[nodiscard]] std::span<T> values() noexcept
    {
        return m_values;
    }
    [[nodiscard]] std::span<const T> values() const noexcept
    {
        return m_values;
    }
    [[nodiscard]] std::span<const int> inner_indices() const noexcept
    {
        return m_indices;
    }
    [[nodiscard]] std::span<const int> outer_starts() const noexcept
    {
        return m_starts;
    }

private:
    std::size_t m_rows;
    std::vector<T> m_values;
    std::vector<int> m_indices;
    std::vector<int> m_starts;
};
} // namespace mne

#endif // MATH_SPARSE_MATRIX_H
