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
#include <cmath>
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
#include <type_traits>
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

MATHSHARED_EXPORT void validate_csc(std::size_t rows, std::size_t count, std::span<const int> indices, std::span<const int> starts);
} // namespace detail

template<typename T>
requires(ArithmeticScalar<T> || std::same_as<T, int>) class Vector;

/**
 * @brief Owning, value-initialized matrix.
 *
 * Borrow views only from lvalues; reassignment invalidates them.
 * For offline formulas, `A * B` is matrix multiplication and `A * x` applies A to a vector.
 * `A.T()` transposes; `A.H()` also conjugates. Scalar multiplication works on either side.
 * For example, `X * X.T() / (n - 1)` is the sample covariance of n centred real columns.
 * Use preallocated linalg kernels in real-time code.
 *
 * @snippet ex_math/main.cpp native_dense
 * @since 3.0.0
 */
template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>) class Matrix
{
public:
    Matrix() = default;
    MATHSHARED_EXPORT Matrix(std::size_t rows, std::size_t columns);
    Matrix(const Matrix&) = default;
    Matrix(Matrix&& other) noexcept
    : m_values(std::move(other.m_values))
    , m_rows(std::exchange(other.m_rows, 0))
    , m_columns(std::exchange(other.m_columns, 0))
    {
    }
    MATHSHARED_EXPORT Matrix& operator=(Matrix other) noexcept;

    [[nodiscard]] MatrixView<Scalar> view() & noexcept
    {
        return MatrixView<Scalar>(m_values.data(), m_rows, m_columns);
    }
    [[nodiscard]] MatrixView<const Scalar> view() const& noexcept
    {
        return MatrixView<const Scalar>(m_values.data(), m_rows, m_columns);
    }
    MatrixView<const Scalar> view() const&& = delete;
    operator MatrixView<Scalar>() & noexcept
    {
        return view();
    }
    operator MatrixView<const Scalar>() const& noexcept
    {
        return view();
    }
    operator MatrixView<const Scalar>() const&& = delete;
    [[nodiscard]] std::size_t extent(std::size_t axis) const noexcept
    {
        return view().extent(axis);
    }
    [[nodiscard]] std::size_t size() const noexcept
    {
        return m_values.size();
    }
    [[nodiscard]] Scalar* data_handle() noexcept
    {
        return m_values.data();
    }
    [[nodiscard]] const Scalar* data_handle() const noexcept
    {
        return m_values.data();
    }
    Scalar& operator[](std::size_t row, std::size_t column) noexcept
    {
        return view()[row, column];
    }
    const Scalar& operator[](std::size_t row, std::size_t column) const noexcept
    {
        return view()[row, column];
    }

    /**
     * Allocating, non-conjugating transpose for offline use.
     *
     * @return A new matrix with rows and columns exchanged.
     * @since 3.0.0
     */
    [[nodiscard]] MATHSHARED_EXPORT Matrix transpose() const requires ArithmeticScalar<Scalar>;
    /** @return Frobenius norm, scaled to avoid overflow and underflow of intermediate squares. @since 3.0.0 */
    [[nodiscard]] MATHSHARED_EXPORT decltype(std::abs(Scalar{})) norm() const requires ArithmeticScalar<Scalar>;
    /** @return Non-conjugating transpose, as in `X.T() * X`. @since 3.0.0 */
    [[nodiscard]] MATHSHARED_EXPORT Matrix T() const requires ArithmeticScalar<Scalar>;
    /** @return Hermitian (conjugate) transpose, as in `X.H() * X`. @since 3.0.0 */
    [[nodiscard]] MATHSHARED_EXPORT Matrix H() const requires ArithmeticScalar<Scalar>;
    /**
     * Allocating offline arithmetic. Incompatible dimensions throw std::invalid_argument.
     *
     * @param[in] rhs Matrix of the same shape.
     * @return Element-wise sum in independent storage.
     * @since 3.0.0
     */
    [[nodiscard]] MATHSHARED_EXPORT Matrix operator+(const Matrix& rhs) const requires ArithmeticScalar<Scalar>;
    /**
     * @param[in] rhs Matrix of the same dimensions.
     * @return Element-wise difference.
     * @since 3.0.0
     */
    [[nodiscard]] MATHSHARED_EXPORT Matrix operator-(const Matrix& rhs) const requires ArithmeticScalar<Scalar>;
    /**
     * @param[in] rhs Right factor with one row per column of the left factor.
     * @return Matrix product.
     * @since 3.0.0
     */
    [[nodiscard]] MATHSHARED_EXPORT Matrix operator*(const Matrix& rhs) const requires ArithmeticScalar<Scalar>;
    /**
     * @param[in] rhs Vector with one entry per matrix column.
     * @return Matrix-vector product with one entry per row.
     * @since 3.0.0
     */
    [[nodiscard]] MATHSHARED_EXPORT Vector<Scalar> operator*(const Vector<Scalar>& rhs) const requires ArithmeticScalar<Scalar>;
    /** @return A negated copy of this matrix. @since 3.0.0 */
    [[nodiscard]] MATHSHARED_EXPORT Matrix operator-() const requires ArithmeticScalar<Scalar>;
    /**
     * @param[in] rhs Matrix of the same shape to add.
     * @return This matrix after addition.
     * @since 3.0.0
     */
    MATHSHARED_EXPORT Matrix& operator+=(const Matrix& rhs) requires ArithmeticScalar<Scalar>;
    /**
     * @param[in] rhs Matrix of the same shape to subtract.
     * @return This matrix after subtraction.
     * @since 3.0.0
     */
    MATHSHARED_EXPORT Matrix& operator-=(const Matrix& rhs) requires ArithmeticScalar<Scalar>;
    /**
     * @param[in] factor Scalar multiplier.
     * @return This matrix after scaling.
     * @since 3.0.0
     */
    MATHSHARED_EXPORT Matrix& operator*=(Scalar factor) requires ArithmeticScalar<Scalar>;
    /**
     * @param[in] divisor Nonzero scalar. Zero throws std::domain_error before any change.
     * @return This matrix after division.
     * @since 3.0.0
     */
    MATHSHARED_EXPORT Matrix& operator/=(Scalar divisor) requires ArithmeticScalar<Scalar>;

private:
    std::vector<Scalar, detail::NumericAllocator<Scalar>> m_values;
    std::size_t m_rows = 0;
    std::size_t m_columns = 0;
};

/**
 * @brief Owning, value-initialized vector with the same alignment as Matrix.
 *
 * Use `y - A * x` for a residual or `x -= rate * gradient` for a step. Vector addition and
 * subtraction require equal lengths. Scalar multiplication works on either side.
 *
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

    /** @return Euclidean norm, scaled to avoid overflow and underflow of intermediate squares. @since 3.0.0 */
    [[nodiscard]] MATHSHARED_EXPORT decltype(std::abs(T{})) norm() const requires ArithmeticScalar<T>;
    /**
     * @param[in] rhs Vector of the same length.
     * @return Element-wise sum.
     * @since 3.0.0
     */
    [[nodiscard]] MATHSHARED_EXPORT Vector operator+(const Vector& rhs) const requires ArithmeticScalar<T>;
    /**
     * @param[in] rhs Vector of the same length.
     * @return Element-wise difference.
     * @since 3.0.0
     */
    [[nodiscard]] MATHSHARED_EXPORT Vector operator-(const Vector& rhs) const requires ArithmeticScalar<T>;
    /** @return A negated copy of this vector. @since 3.0.0 */
    [[nodiscard]] MATHSHARED_EXPORT Vector operator-() const requires ArithmeticScalar<T>;
    /**
     * @param[in] rhs Vector of the same length to add.
     * @return This vector after addition.
     * @since 3.0.0
     */
    MATHSHARED_EXPORT Vector& operator+=(const Vector& rhs) requires ArithmeticScalar<T>;
    /**
     * @param[in] rhs Vector of the same length to subtract.
     * @return This vector after subtraction.
     * @since 3.0.0
     */
    MATHSHARED_EXPORT Vector& operator-=(const Vector& rhs) requires ArithmeticScalar<T>;
    /**
     * @param[in] factor Scalar multiplier.
     * @return This vector after scaling.
     * @since 3.0.0
     */
    MATHSHARED_EXPORT Vector& operator*=(T factor) requires ArithmeticScalar<T>;
    /**
     * @param[in] divisor Nonzero scalar. Zero throws std::domain_error before any change.
     * @return This vector after division.
     * @since 3.0.0
     */
    MATHSHARED_EXPORT Vector& operator/=(T divisor) requires ArithmeticScalar<T>;

private:
    std::vector<T, detail::NumericAllocator<T>> m_values;
};

/**
 * @param[in] matrix Input matrix.
 * @param[in] factor Scalar multiplier.
 * @return Scaled matrix, reusing temporary storage.
 * @since 3.0.0
 */
template<ArithmeticScalar S>
[[nodiscard]] MATHSHARED_EXPORT Matrix<S> operator*(Matrix<S> matrix, std::type_identity_t<S> factor);
/**
 * @param[in] factor Scalar multiplier.
 * @param[in] matrix Input matrix.
 * @return Scaled matrix.
 * @since 3.0.0
 */
template<ArithmeticScalar S>
[[nodiscard]] MATHSHARED_EXPORT Matrix<S> operator*(std::type_identity_t<S> factor, Matrix<S> matrix);
/**
 * @param[in] matrix Input matrix.
 * @param[in] divisor Nonzero scalar. Zero throws std::domain_error.
 * @return Matrix of quotients.
 * @since 3.0.0
 */
template<ArithmeticScalar S>
[[nodiscard]] MATHSHARED_EXPORT Matrix<S> operator/(Matrix<S> matrix, std::type_identity_t<S> divisor);
/**
 * @param[in] vector Input vector.
 * @param[in] factor Scalar multiplier.
 * @return Scaled vector, reusing temporary storage.
 * @since 3.0.0
 */
template<ArithmeticScalar S>
[[nodiscard]] MATHSHARED_EXPORT Vector<S> operator*(Vector<S> vector, std::type_identity_t<S> factor);
/**
 * @param[in] factor Scalar multiplier.
 * @param[in] vector Input vector.
 * @return Scaled vector.
 * @since 3.0.0
 */
template<ArithmeticScalar S>
[[nodiscard]] MATHSHARED_EXPORT Vector<S> operator*(std::type_identity_t<S> factor, Vector<S> vector);
/**
 * @param[in] vector Input vector.
 * @param[in] divisor Nonzero scalar. Zero throws std::domain_error.
 * @return Vector of quotients.
 * @since 3.0.0
 */
template<ArithmeticScalar S>
[[nodiscard]] MATHSHARED_EXPORT Vector<S> operator/(Vector<S> vector, std::type_identity_t<S> divisor);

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
        detail::validate_csc(rows, m_values.size(), m_indices, m_starts);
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
