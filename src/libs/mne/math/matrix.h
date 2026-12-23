//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     matrix.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Native numeric storage, column-major views, fixed geometry and sparse columns.
 */

#ifndef MATH_MATRIX_H
#define MATH_MATRIX_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "math_global.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <complex>
#include <concepts>
#include <cstddef>
#include <limits>
#include <mdspan>
#include <memory_resource>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace mne
{

/**
 * Validate the capacity and element strides before borrowing a column-major matrix. The caller owns the storage.
 * @param[in] storage Contiguous CPU memory of the requested scalar type.
 * @param[in] rows Number of rows.
 * @param[in] columns Number of columns.
 * @param[in] row_stride Distance between rows in elements.
 * @param[in] column_stride Distance between columns in elements.
 * @return A non-owning view, or nullopt if the layout or storage length is incompatible.
 * @since 3.0.0
 */
template<typename T, std::size_t Extent>
[[nodiscard]] constexpr std::optional<MatrixView<T>> checked_matrix_view(std::span<T, Extent> storage, std::size_t rows, std::size_t columns,
                                                                         std::size_t row_stride, std::size_t column_stride) noexcept
{
    if (rows && columns && ((rows > 1 && row_stride != 1) || (columns > 1 && column_stride != rows) || columns > storage.size() / rows)) {
        return std::nullopt;
    }
    return MatrixView<T>(storage.data(), rows, columns);
}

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

namespace detail
{

// Keep the alignment constant across translation units compiled for different target CPUs.
template<typename T>
struct NumericAllocator
{
    using value_type = T;
    NumericAllocator() = default;
    template<typename U>
    NumericAllocator(const NumericAllocator<U>&) noexcept
    {
    }

    [[nodiscard]] T* allocate(std::size_t count)
    {
        if (count > std::numeric_limits<std::size_t>::max() / sizeof(T)) {
            throw std::bad_array_new_length();
        }
        return static_cast<T*>(std::pmr::new_delete_resource()->allocate(count * sizeof(T), 64));
    }

    void deallocate(T* data, std::size_t count) noexcept
    {
        std::pmr::new_delete_resource()->deallocate(data, count * sizeof(T), 64);
    }

    bool operator==(const NumericAllocator&) const noexcept = default;
};
} // namespace detail

/**
 * @brief Owning, value-initialized matrix.
 *
 * Borrow views only from lvalues; reassignment invalidates them.
 *
 * @snippet ex_math/main.cpp native_dense
 * @since 3.0.0
 */
template<typename T>
requires(ArithmeticScalar<T> || std::same_as<T, int>) class Matrix
{
public:
    Matrix() = default;
    Matrix(std::size_t rows, std::size_t columns)
    : m_rows(rows)
    , m_columns(columns)
    {
        if (rows != 0 && columns > m_values.max_size() / rows) {
            throw std::length_error("Matrix dimensions exceed the storage limit");
        }
        m_values.resize(rows * columns);
    }
    Matrix(const Matrix&) = default;
    Matrix(Matrix&& other) noexcept
    : m_values(std::move(other.m_values))
    , m_rows(std::exchange(other.m_rows, 0))
    , m_columns(std::exchange(other.m_columns, 0))
    {
    }
    Matrix& operator=(Matrix other) noexcept
    {
        m_values.swap(other.m_values);
        std::swap(m_rows, other.m_rows);
        std::swap(m_columns, other.m_columns);
        return *this;
    }

    [[nodiscard]] MatrixView<T> view() & noexcept
    {
        return MatrixView<T>(m_values.data(), m_rows, m_columns);
    }
    [[nodiscard]] MatrixView<const T> view() const& noexcept
    {
        return MatrixView<const T>(m_values.data(), m_rows, m_columns);
    }
    MatrixView<const T> view() const&& = delete;
    operator MatrixView<T>() & noexcept
    {
        return view();
    }
    operator MatrixView<const T>() const& noexcept
    {
        return view();
    }
    operator MatrixView<const T>() const&& = delete;
    [[nodiscard]] std::size_t extent(std::size_t axis) const noexcept
    {
        return view().extent(axis);
    }
    [[nodiscard]] std::size_t size() const noexcept
    {
        return m_values.size();
    }
    [[nodiscard]] T* data_handle() noexcept
    {
        return m_values.data();
    }
    [[nodiscard]] const T* data_handle() const noexcept
    {
        return m_values.data();
    }
    T& operator[](std::size_t row, std::size_t column) noexcept
    {
        return view()[row, column];
    }
    const T& operator[](std::size_t row, std::size_t column) const noexcept
    {
        return view()[row, column];
    }

    /**
     * Allocating, non-conjugating transpose for offline use.
     *
     * @return A new matrix with rows and columns exchanged.
     * @since 3.0.0
     */
    [[nodiscard]] MATHSHARED_EXPORT Matrix transpose() const requires ArithmeticScalar<T>;
    /**
     * Allocating offline arithmetic. Incompatible dimensions throw std::invalid_argument.
     *
     * @param[in] rhs Matrix of the same shape.
     * @return Element-wise sum in independent storage.
     * @since 3.0.0
     */
    [[nodiscard]] MATHSHARED_EXPORT Matrix operator+(const Matrix& rhs) const requires ArithmeticScalar<T>;
    /**
     * @param[in] rhs Matrix of the same dimensions.
     * @return Element-wise difference.
     * @since 3.0.0
     */
    [[nodiscard]] MATHSHARED_EXPORT Matrix operator-(const Matrix& rhs) const requires ArithmeticScalar<T>;
    /**
     * @param[in] rhs Right factor with one row per column of the left factor.
     * @return Matrix product.
     * @since 3.0.0
     */
    [[nodiscard]] MATHSHARED_EXPORT Matrix operator*(const Matrix& rhs) const requires ArithmeticScalar<T>;

private:
    std::vector<T, detail::NumericAllocator<T>> m_values;
    std::size_t m_rows = 0;
    std::size_t m_columns = 0;
};

/**
 * @brief Owning, value-initialized vector with the same alignment as Matrix.
 * @snippet ex_math/main.cpp native_dense
 * @since 3.0.0
 */
template<typename T>
requires(ArithmeticScalar<T> || std::same_as<T, int>) class Vector
{
public:
    Vector() = default;
    explicit Vector(std::size_t size)
    : m_values(size)
    {
    }
    [[nodiscard]] VectorView<T> view() & noexcept
    {
        return m_values;
    }
    [[nodiscard]] VectorView<const T> view() const& noexcept
    {
        return m_values;
    }
    VectorView<const T> view() const&& = delete;
    operator VectorView<T>() & noexcept
    {
        return view();
    }
    operator VectorView<const T>() const& noexcept
    {
        return view();
    }
    operator VectorView<const T>() const&& = delete;
    [[nodiscard]] std::size_t size() const noexcept
    {
        return m_values.size();
    }
    [[nodiscard]] T* data_handle() noexcept
    {
        return m_values.data();
    }
    [[nodiscard]] const T* data_handle() const noexcept
    {
        return m_values.data();
    }
    T& operator[](std::size_t i) noexcept
    {
        return m_values[i];
    }
    const T& operator[](std::size_t i) const noexcept
    {
        return m_values[i];
    }

private:
    std::vector<T, detail::NumericAllocator<T>> m_values;
};

/**
 * @brief Zero-based compressed sparse columns.
 *
 * Each column has strictly increasing row indices. Only values may be edited.
 *
 * @snippet ex_math/main.cpp native_sparse
 * @since 3.0.0
 */
template<typename T>
class SparseMatrix
{
public:
    /**
     * The number of columns is outer_starts.size() - 1. Throws std::invalid_argument for invalid CSC.
     *
     * @param[in] rows Row count.
     * @param[in] values Nonzero coefficients grouped by column.
     * @param[in] inner_indices Strictly increasing row numbers within each column.
     * @param[in] outer_starts Column offsets starting at zero and ending at the number of values.
     * @since 3.0.0
     */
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

#endif // MATH_MATRIX_H
