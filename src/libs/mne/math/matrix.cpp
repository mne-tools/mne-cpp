//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     matrix.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Compiled offline arithmetic for owning matrices and vectors, and sparse storage validation.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "matrix.h"
#include "linalg_kernels.h"
#include "private/eigen_bridge.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <complex>
#include <cstddef>
#include <limits>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace mne
{
using detail::as_eigen;

void detail::validate_csc(std::size_t rows, std::size_t count, std::span<const int> indices, std::span<const int> starts)
{
    constexpr std::size_t limit = std::numeric_limits<int>::max();
    if (rows > limit || count > limit || indices.size() != count || starts.empty() ||
        starts.size() - 1 > limit || starts.front() != 0 || starts.back() != static_cast<int>(count)) {
        throw std::invalid_argument("Invalid CSC dimensions or buffer lengths");
    }
    std::size_t pos = 0;
    for (const int end : starts) {
        if (end < 0 || static_cast<std::size_t>(end) < pos || static_cast<std::size_t>(end) > count) {
            throw std::invalid_argument("Invalid CSC column offset");
        }
        int previous = -1;
        while (pos < static_cast<std::size_t>(end)) {
            const int row = indices[pos++];
            if (row <= previous || static_cast<std::size_t>(row) >= rows) {
                throw std::invalid_argument("Invalid or unordered CSC row index");
            }
            previous = row;
        }
    }
}

//=============================================================================================================

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>)
    Matrix<Scalar>::Matrix(std::size_t rows, std::size_t columns)
: m_rows(rows)
, m_columns(columns)
{
    if (rows != 0 && columns > m_values.max_size() / rows) {
        throw std::length_error("Matrix dimensions exceed the storage limit");
    }
    m_values.resize(rows * columns);
}

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>)
    Matrix<Scalar>& Matrix<Scalar>::operator=(Matrix other) noexcept
{
    m_values.swap(other.m_values);
    std::swap(m_rows, other.m_rows);
    std::swap(m_columns, other.m_columns);
    return *this;
}

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>)
    Matrix<Scalar> Matrix<Scalar>::transpose() const requires ArithmeticScalar<Scalar>
{
    Matrix result(m_columns, m_rows);
    as_eigen(result.view()) = as_eigen(view()).transpose();
    return result;
}

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>) decltype(std::abs(Scalar{})) Matrix<Scalar>::norm() const requires ArithmeticScalar<Scalar>
{
    return as_eigen(view()).stableNorm();
}

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>) decltype(std::abs(Scalar{})) Vector<Scalar>::norm() const requires ArithmeticScalar<Scalar>
{
    return as_eigen(MatrixView<const Scalar>(data_handle(), size(), 1)).stableNorm();
}

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>)
    Matrix<Scalar> Matrix<Scalar>::T() const requires ArithmeticScalar<Scalar>
{
    return transpose();
}

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>)
    Matrix<Scalar> Matrix<Scalar>::H() const requires ArithmeticScalar<Scalar>
{
    Matrix result(m_columns, m_rows);
    as_eigen(result.view()) = as_eigen(view()).adjoint();
    return result;
}

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>)
    Matrix<Scalar> Matrix<Scalar>::operator*(const Matrix & rhs) const requires ArithmeticScalar<Scalar>
{
    if (m_columns != rhs.m_rows) {
        throw std::invalid_argument("Matrix product dimensions differ");
    }
    Matrix result(m_rows, rhs.m_columns);
    if (m_columns != 0 && result.size() != 0) {
        as_eigen(result.view()).noalias() = as_eigen(view()) * as_eigen(rhs.view());
    }
    return result;
}

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>)
    Vector<Scalar> Matrix<Scalar>::operator*(const Vector<Scalar>& rhs) const requires ArithmeticScalar<Scalar>
{
    Vector<Scalar> result(m_rows);
    if (!linalg::matrix_vector_product(view(), rhs.view(), result.view())) {
        throw std::invalid_argument("Matrix and vector dimensions differ");
    }
    return result;
}

//=============================================================================================================

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>)
    Matrix<Scalar>& Matrix<Scalar>::operator+=(const Matrix & rhs) requires ArithmeticScalar<Scalar>
{
    if (m_rows != rhs.m_rows || m_columns != rhs.m_columns) {
        throw std::invalid_argument("Matrix shapes differ");
    }
    as_eigen(view()) += as_eigen(rhs.view());
    return *this;
}

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>)
    Matrix<Scalar>& Matrix<Scalar>::operator-=(const Matrix & rhs) requires ArithmeticScalar<Scalar>
{
    if (m_rows != rhs.m_rows || m_columns != rhs.m_columns) {
        throw std::invalid_argument("Matrix shapes differ");
    }
    as_eigen(view()) -= as_eigen(rhs.view());
    return *this;
}

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>)
    Vector<Scalar>& Vector<Scalar>::operator+=(const Vector & rhs) requires ArithmeticScalar<Scalar>
{
    if (size() != rhs.size()) {
        throw std::invalid_argument("Vector lengths differ");
    }
    for (std::size_t i = 0; i < size(); ++i) {
        m_values[i] += rhs[i];
    }
    return *this;
}

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>)
    Vector<Scalar>& Vector<Scalar>::operator-=(const Vector & rhs) requires ArithmeticScalar<Scalar>
{
    if (size() != rhs.size()) {
        throw std::invalid_argument("Vector lengths differ");
    }
    for (std::size_t i = 0; i < size(); ++i) {
        m_values[i] -= rhs[i];
    }
    return *this;
}

//=============================================================================================================

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>)
    Matrix<Scalar> Matrix<Scalar>::operator+(const Matrix & rhs) const requires ArithmeticScalar<Scalar>
{
    Matrix result(*this);
    result += rhs;
    return result;
}

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>)
    Matrix<Scalar> Matrix<Scalar>::operator-(const Matrix & rhs) const requires ArithmeticScalar<Scalar>
{
    Matrix result(*this);
    result -= rhs;
    return result;
}

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>)
    Vector<Scalar> Vector<Scalar>::operator+(const Vector & rhs) const requires ArithmeticScalar<Scalar>
{
    Vector result(*this);
    result += rhs;
    return result;
}

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>)
    Vector<Scalar> Vector<Scalar>::operator-(const Vector & rhs) const requires ArithmeticScalar<Scalar>
{
    Vector result(*this);
    result -= rhs;
    return result;
}

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>)
    Matrix<Scalar> Matrix<Scalar>::operator-() const requires ArithmeticScalar<Scalar>
{
    return *this * Scalar{-1};
}

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>)
    Vector<Scalar> Vector<Scalar>::operator-() const requires ArithmeticScalar<Scalar>
{
    return *this * Scalar{-1};
}

//=============================================================================================================

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>)
    Matrix<Scalar>& Matrix<Scalar>::operator*=(Scalar factor) requires ArithmeticScalar<Scalar>
{
    for (auto& value : m_values) {
        value *= factor;
    }
    return *this;
}

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>)
    Matrix<Scalar>& Matrix<Scalar>::operator/=(Scalar divisor) requires ArithmeticScalar<Scalar>
{
    if (divisor == Scalar{}) {
        throw std::domain_error("Matrix division by zero");
    }
    for (auto& value : m_values) {
        value /= divisor;
    }
    return *this;
}

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>)
    Vector<Scalar>& Vector<Scalar>::operator*=(Scalar factor) requires ArithmeticScalar<Scalar>
{
    for (auto& value : m_values) {
        value *= factor;
    }
    return *this;
}

template<typename Scalar>
requires(ArithmeticScalar<Scalar> || std::same_as<Scalar, int>)
    Vector<Scalar>& Vector<Scalar>::operator/=(Scalar divisor) requires ArithmeticScalar<Scalar>
{
    if (divisor == Scalar{}) {
        throw std::domain_error("Vector division by zero");
    }
    for (auto& value : m_values) {
        value /= divisor;
    }
    return *this;
}

template<ArithmeticScalar S>
Matrix<S> operator*(Matrix<S> matrix, std::type_identity_t<S> factor)
{
    matrix *= factor;
    return matrix;
}

template<ArithmeticScalar S>
Matrix<S> operator*(std::type_identity_t<S> factor, Matrix<S> matrix)
{
    matrix *= factor;
    return matrix;
}

template<ArithmeticScalar S>
Matrix<S> operator/(Matrix<S> matrix, std::type_identity_t<S> divisor)
{
    matrix /= divisor;
    return matrix;
}

template<ArithmeticScalar S>
Vector<S> operator*(Vector<S> vector, std::type_identity_t<S> factor)
{
    vector *= factor;
    return vector;
}

template<ArithmeticScalar S>
Vector<S> operator*(std::type_identity_t<S> factor, Vector<S> vector)
{
    vector *= factor;
    return vector;
}

template<ArithmeticScalar S>
Vector<S> operator/(Vector<S> vector, std::type_identity_t<S> divisor)
{
    vector /= divisor;
    return vector;
}

// Instantiate each class as a unit: MSVC cannot match the constrained members individually (C3190).
#define MNE_INSTANTIATE_DENSE(S)                                      \
    template class Matrix<S>;                                         \
    template class Vector<S>;                                         \
    template MATHSHARED_EXPORT Matrix<S> operator* <S>(Matrix<S>, S); \
    template MATHSHARED_EXPORT Matrix<S> operator* <S>(S, Matrix<S>); \
    template MATHSHARED_EXPORT Matrix<S> operator/ <S>(Matrix<S>, S); \
    template MATHSHARED_EXPORT Vector<S> operator* <S>(Vector<S>, S); \
    template MATHSHARED_EXPORT Vector<S> operator* <S>(S, Vector<S>); \
    template MATHSHARED_EXPORT Vector<S> operator/ <S>(Vector<S>, S);

MNE_INSTANTIATE_DENSE(float)
MNE_INSTANTIATE_DENSE(double)
MNE_INSTANTIATE_DENSE(std::complex<double>)
#undef MNE_INSTANTIATE_DENSE

template class Matrix<int>;
} // namespace mne
