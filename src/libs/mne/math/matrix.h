//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     matrix.h
 * @author   MNE-CPP Authors <info@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Aligned, owning column-major matrices and contiguous vectors.
 */

#ifndef MATH_MATRIX_H
#define MATH_MATRIX_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "math_global.h"
#include "matrix_view.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <complex>
#include <concepts>
#include <cstddef>
#include <limits>
#include <memory_resource>
#include <new>
#include <stdexcept>
#include <utility>
#include <vector>

namespace mne
{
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

/** Scalars with compiled offline arithmetic. @since 3.0.0 */
template<typename T>
concept ArithmeticScalar = std::same_as<T, float> || std::same_as<T, double> || std::same_as<T, std::complex<double>>;

/** Owning, value-initialized matrix. Borrow views only from lvalues; reassignment invalidates them. @since 3.0.0 */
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

    /** Allocating, non-conjugating transpose for offline use. @since 3.0.0 */
    [[nodiscard]] MATHSHARED_EXPORT Matrix transpose() const requires ArithmeticScalar<T>;
    /** Allocating offline arithmetic. Incompatible dimensions throw std::invalid_argument. @since 3.0.0 */
    [[nodiscard]] MATHSHARED_EXPORT Matrix operator+(const Matrix& rhs) const requires ArithmeticScalar<T>;
    [[nodiscard]] MATHSHARED_EXPORT Matrix operator-(const Matrix& rhs) const requires ArithmeticScalar<T>;
    [[nodiscard]] MATHSHARED_EXPORT Matrix operator*(const Matrix& rhs) const requires ArithmeticScalar<T>;

private:
    std::vector<T, detail::NumericAllocator<T>> m_values;
    std::size_t m_rows = 0;
    std::size_t m_columns = 0;
};

/** Owning, value-initialized vector with the same alignment as Matrix. @since 3.0.0 */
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
} // namespace mne

#endif // MATH_MATRIX_H
