//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mne_math.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Compiled dense operations and the private solver backend.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mne_math.h"

#include "linalg.h"
#include "private/eigen_bridge.h"
#ifdef MNE_USE_LAPACK
#include <Eigen/src/misc/lapacke.h>
#else
#include <Eigen/Cholesky>
#include <Eigen/Eigenvalues>
#include <Eigen/SVD>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cassert>
#include <cmath>
#include <complex>
#include <cstddef>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace mne
{
using detail::as_eigen;

template<ArithmeticScalar T>
Matrix<T> add_or_subtract(const Matrix<T>& a, const Matrix<T>& b, bool subtract)
{
    if (a.extent(0) != b.extent(0) || a.extent(1) != b.extent(1)) {
        throw std::invalid_argument("Matrix shapes differ");
    }
    Matrix<T> result(a.extent(0), a.extent(1));
    if (subtract) {
        as_eigen(result.view()) = as_eigen(a.view()) - as_eigen(b.view());
    } else {
        as_eigen(result.view()) = as_eigen(a.view()) + as_eigen(b.view());
    }
    return result;
}

template<typename T>
requires(ArithmeticScalar<T> || std::same_as<T, int>)
    Matrix<T> Matrix<T>::operator+(const Matrix & rhs) const requires ArithmeticScalar<T>
{
    return add_or_subtract(*this, rhs, false);
}

template<typename T>
requires(ArithmeticScalar<T> || std::same_as<T, int>)
    Matrix<T> Matrix<T>::operator-(const Matrix & rhs) const requires ArithmeticScalar<T>
{
    return add_or_subtract(*this, rhs, true);
}

template<typename T>
requires(ArithmeticScalar<T> || std::same_as<T, int>)
    Matrix<T> Matrix<T>::operator*(const Matrix & rhs) const requires ArithmeticScalar<T>
{
    if (extent(1) != rhs.extent(0)) {
        throw std::invalid_argument("Matrix product dimensions differ");
    }
    Matrix<T> result(extent(0), rhs.extent(1));
    as_eigen(result.view()).noalias() = as_eigen(view()) * as_eigen(rhs.view());
    return result;
}

template<typename T>
requires(ArithmeticScalar<T> || std::same_as<T, int>)
    Matrix<T> Matrix<T>::transpose() const requires ArithmeticScalar<T>
{
    Matrix<T> result(extent(1), extent(0));
    as_eigen(result.view()) = as_eigen(view()).transpose();
    return result;
}

namespace linalg
{
template<ArithmeticScalar T>
bool matrix_product(std::type_identity_t<MatrixView<const T>> a, std::type_identity_t<MatrixView<const T>> b, MatrixView<T> c) noexcept MNE_NONBLOCKING
{
    if (a.extent(1) != b.extent(0) || c.extent(0) != a.extent(0) || c.extent(1) != b.extent(1)) {
        return false;
    }
    for (std::size_t j = 0; j < c.extent(1); ++j) {
        for (std::size_t i = 0; i < c.extent(0); ++i) {
            c[i, j] = T{};
        }
        for (std::size_t k = 0; k < a.extent(1); ++k) {
            const T factor = b[k, j];
            for (std::size_t i = 0; i < a.extent(0); ++i) {
                c[i, j] += a[i, k] * factor;
            }
        }
    }
    return true;
}

template<ArithmeticScalar T>
bool matrix_vector_product(std::type_identity_t<MatrixView<const T>> a, std::type_identity_t<VectorView<const T>> x, VectorView<T> y) noexcept MNE_NONBLOCKING
{
    return matrix_product(a, MatrixView<const T>(x.data(), x.size(), 1), MatrixView<T>(y.data(), y.size(), 1));
}

template<ArithmeticScalar T>
T dot(VectorView<const T> x, VectorView<const T> y) noexcept MNE_NONBLOCKING
{
    assert(x.size() == y.size());
    T result{};
    for (std::size_t i = 0; i < x.size(); ++i) {
        result += x[i] * y[i];
    }
    return result;
}

template<ArithmeticScalar T>
bool symmetric_matrix_rank_k_update(std::type_identity_t<T> alpha, std::type_identity_t<MatrixView<const T>> a, MatrixView<T> c, Triangle triangle) noexcept MNE_NONBLOCKING
{
    const auto n = a.extent(0);
    if (c.extent(0) != n || c.extent(1) != n) {
        return false;
    }
    for (std::size_t j = 0; j < n; ++j) {
        const auto end = triangle == lower_triangle ? n : j + 1;
        for (std::size_t i = triangle == lower_triangle ? j : 0; i < end; ++i) {
            T sum{};
            for (std::size_t k = 0; k < a.extent(1); ++k) {
                sum += a[i, k] * a[j, k];
            }
            c[i, j] += alpha * sum;
        }
    }
    return true;
}

template<ArithmeticScalar T>
bool triangular_matrix_matrix_left_solve(std::type_identity_t<MatrixView<const T>> a, Triangle triangle, Diagonal diagonal,
                                         std::type_identity_t<MatrixView<const T>> b, MatrixView<T> x) noexcept MNE_NONBLOCKING
{
    const auto n = a.extent(0);
    if (a.extent(1) != n || b.extent(0) != n || x.extent(0) != n || x.extent(1) != b.extent(1)) {
        return false;
    }
    if (diagonal == explicit_diagonal) {
        for (std::size_t i = 0; i < n; ++i) {
            if (a[i, i] == T{}) {
                return false;
            }
        }
    }
    for (std::size_t j = 0; j < x.extent(1); ++j) {
        for (std::size_t step = 0; step < n; ++step) {
            const auto i = triangle == lower_triangle ? step : n - step - 1;
            T value = b[i, j];
            for (std::size_t k = triangle == lower_triangle ? 0 : i + 1; k < (triangle == lower_triangle ? i : n); ++k) {
                value -= a[i, k] * x[k, j];
            }
            x[i, j] = diagonal == implicit_unit_diagonal ? value : value / a[i, i];
        }
    }
    return true;
}

namespace
{
template<typename T>
using Dense = Eigen::Matrix<T, Eigen::Dynamic, Eigen::Dynamic, Eigen::ColMajor>;

#ifdef MNE_USE_LAPACK
// Use the LP64 Fortran entry points declared by the private backend. LAPACK overwrites its inputs, so only
// offline work arrays are passed to it; the borrowed input and the public ABI are independent of the provider.
static_assert(sizeof(lapack_int) == 4);

template<typename T, typename Call>
bool with_workspace(Call call)
{
    int length = -1;
    int status = 0;
    T query{};
    call(&query, &length, &status);
    const double requested = std::real(query);
    if (status != 0 || !(requested >= 1 && requested <= std::numeric_limits<int>::max())) {
        return false;
    }
    length = static_cast<int>(std::ceil(requested));
    std::vector<T> work(static_cast<std::size_t>(length));
    call(work.data(), &length, &status);
    return status == 0;
}

template<typename T>
bool lapack_eigenproblem(MatrixView<const T> a, MatrixView<const T> b, VectorView<Real<T>> values, MatrixView<T> vectors)
{
    if (values.size() > std::numeric_limits<int>::max() / 3) {
        return false;
    }
    int n = static_cast<int>(values.size());
    int problem = 1;
    char job = 'V';
    char triangle = 'L';
    Dense<T> left = as_eigen(a);
    Dense<T> right;
    if (!b.empty()) {
        right = as_eigen(b);
    }
    std::vector<Real<T>> spectrum(values.size());
    std::vector<double> realWork;
    if constexpr (std::same_as<T, std::complex<double>>) {
        realWork.resize(3 * values.size());
    }
    const bool ok = with_workspace<T>([&](T* work, int* length, int* status) {
        if constexpr (std::same_as<T, std::complex<double>>) {
            if (b.empty()) {
                LAPACK_zheev(&job, &triangle, &n, left.data(), &n, spectrum.data(), work, length, realWork.data(), status);
            } else {
                LAPACK_zhegv(&problem, &job, &triangle, &n, left.data(), &n, right.data(), &n, spectrum.data(), work, length, realWork.data(), status);
            }
        } else if constexpr (std::same_as<T, float>) {
            if (b.empty()) {
                LAPACK_ssyev(&job, &triangle, &n, left.data(), &n, spectrum.data(), work, length, status);
            } else {
                LAPACK_ssygv(&problem, &job, &triangle, &n, left.data(), &n, right.data(), &n, spectrum.data(), work, length, status);
            }
        } else if (b.empty()) {
            LAPACK_dsyev(&job, &triangle, &n, left.data(), &n, spectrum.data(), work, length, status);
        } else {
            LAPACK_dsygv(&problem, &job, &triangle, &n, left.data(), &n, right.data(), &n, spectrum.data(), work, length, status);
        }
    });
    if (!ok || !left.allFinite() || !std::ranges::all_of(spectrum, [](auto value) { return std::isfinite(value); })) {
        return false;
    }
    as_eigen(vectors) = left;
    std::copy(spectrum.begin(), spectrum.end(), values.begin());
    return true;
}
#endif

template<typename T>
bool hermitian(MatrixView<const T> a, std::size_t n)
{
    if (!n || a.extent(0) != n || a.extent(1) != n) {
        return false;
    }
    const auto matrix = as_eigen(a);
    return matrix.allFinite() && matrix.isApprox(matrix.adjoint());
}
} // namespace

template<ArithmeticScalar T>
bool svd(std::type_identity_t<MatrixView<const T>> a, MatrixView<T> u, VectorView<Real<T>> s, MatrixView<T> vt)
{
    const auto k = std::min(a.extent(0), a.extent(1));
    if (!k || s.size() != k || u.extent(0) != a.extent(0) || u.extent(1) != k || vt.extent(0) != k || vt.extent(1) != a.extent(1) || !as_eigen(a).allFinite()) {
        return false;
    }
#ifdef MNE_USE_LAPACK
    if (std::max(a.extent(0), a.extent(1)) > std::numeric_limits<int>::max() / 5) {
        return false;
    }
    int m = static_cast<int>(a.extent(0));
    int n = static_cast<int>(a.extent(1));
    int ldvt = static_cast<int>(k);
    char job = 'S';
    Dense<T> input = as_eigen(a);
    Dense<T> left(m, ldvt), right(ldvt, n);
    std::vector<Real<T>> spectrum(k);
    std::vector<double> realWork;
    if constexpr (std::same_as<T, std::complex<double>>) {
        realWork.resize(5 * k);
    }
    const bool ok = with_workspace<T>([&](T* work, int* length, int* status) {
        if constexpr (std::same_as<T, std::complex<double>>) {
            LAPACK_zgesvd(&job, &job, &m, &n, input.data(), &m, spectrum.data(), left.data(), &m, right.data(), &ldvt, work, length, realWork.data(), status);
        } else if constexpr (std::same_as<T, float>) {
            LAPACK_sgesvd(&job, &job, &m, &n, input.data(), &m, spectrum.data(), left.data(), &m, right.data(), &ldvt, work, length, status);
        } else {
            LAPACK_dgesvd(&job, &job, &m, &n, input.data(), &m, spectrum.data(), left.data(), &m, right.data(), &ldvt, work, length, status);
        }
    });
    if (!ok || !left.allFinite() || !right.allFinite() || !std::ranges::all_of(spectrum, [](auto value) { return std::isfinite(value); })) {
        return false;
    }
    as_eigen(u) = left;
    as_eigen(vt) = right;
    std::copy(spectrum.begin(), spectrum.end(), s.begin());
#else
    constexpr int flags = Eigen::ComputeThinU | Eigen::ComputeThinV;
    using Solver = std::conditional_t<std::same_as<T, double>, Eigen::BDCSVD<Dense<T>, flags>, Eigen::JacobiSVD<Dense<T>, flags>>;
    const Solver solver(as_eigen(a));
    if (solver.info() != Eigen::Success || !solver.singularValues().allFinite()) {
        return false;
    }
    as_eigen(u) = solver.matrixU();
    as_eigen(vt) = solver.matrixV().adjoint();
    std::copy_n(solver.singularValues().data(), k, s.data());
#endif
    return true;
}

template<ArithmeticScalar T>
bool eigh(std::type_identity_t<MatrixView<const T>> a, VectorView<Real<T>> eigenvalues, MatrixView<T> eigenvectors)
{
    const auto n = eigenvalues.size();
    if (eigenvectors.extent(0) != n || eigenvectors.extent(1) != n || !hermitian(a, n)) {
        return false;
    }
#ifdef MNE_USE_LAPACK
    return lapack_eigenproblem<T>(a, {}, eigenvalues, eigenvectors);
#else
    const Eigen::SelfAdjointEigenSolver<Dense<T>> solver(as_eigen(a));
    if (solver.info() != Eigen::Success || !solver.eigenvalues().allFinite() || !solver.eigenvectors().allFinite()) {
        return false;
    }
    as_eigen(eigenvectors) = solver.eigenvectors();
    std::copy_n(solver.eigenvalues().data(), n, eigenvalues.data());
    return true;
#endif
}

template<ArithmeticScalar T>
bool generalized_eigh(std::type_identity_t<MatrixView<const T>> a, std::type_identity_t<MatrixView<const T>> b, VectorView<Real<T>> eigenvalues, MatrixView<T> eigenvectors)
{
    const auto n = eigenvalues.size();
    if (eigenvectors.extent(0) != n || eigenvectors.extent(1) != n || !hermitian(a, n) || !hermitian(b, n)) {
        return false;
    }
#ifdef MNE_USE_LAPACK
    return lapack_eigenproblem<T>(a, b, eigenvalues, eigenvectors);
#else
    // Whiten with the checked Cholesky factor rather than letting a failed factorization reach the eigensolver.
    const Eigen::LLT<Dense<T>> factor(as_eigen(b));
    if (factor.info() != Eigen::Success) {
        return false;
    }
    Dense<T> reduced = factor.matrixL().solve(as_eigen(a));
    factor.matrixU().template solveInPlace<Eigen::OnTheRight>(reduced);
    if (!reduced.allFinite()) {
        return false;
    }
    const Eigen::SelfAdjointEigenSolver<Dense<T>> solver(reduced);
    if (solver.info() != Eigen::Success || !solver.eigenvalues().allFinite()) {
        return false;
    }
    const Dense<T> vectors = factor.matrixU().solve(solver.eigenvectors());
    if (!vectors.allFinite()) {
        return false;
    }
    as_eigen(eigenvectors) = vectors;
    std::copy_n(solver.eigenvalues().data(), n, eigenvalues.data());
    return true;
#endif
}

template<ArithmeticScalar T>
bool cholesky(std::type_identity_t<MatrixView<const T>> a, MatrixView<T> l)
{
    if (l.extent(0) != l.extent(1) || !hermitian(a, l.extent(0))) {
        return false;
    }
#ifdef MNE_USE_LAPACK
    if (a.extent(0) > std::numeric_limits<int>::max()) {
        return false;
    }
    int n = static_cast<int>(a.extent(0));
    int status = 0;
    char triangle = 'L';
    Dense<T> factor = as_eigen(a);
    if constexpr (std::same_as<T, float>) {
        LAPACK_spotrf(&triangle, &n, factor.data(), &n, &status);
    } else if constexpr (std::same_as<T, double>) {
        LAPACK_dpotrf(&triangle, &n, factor.data(), &n, &status);
    } else {
        LAPACK_zpotrf(&triangle, &n, factor.data(), &n, &status);
    }
    if (status != 0 || !factor.allFinite()) {
        return false;
    }
    as_eigen(l) = factor.template triangularView<Eigen::Lower>();
#else
    const Eigen::LLT<Dense<T>> solver(as_eigen(a));
    if (solver.info() != Eigen::Success || !solver.matrixLLT().allFinite()) {
        return false;
    }
    as_eigen(l) = solver.matrixL();
#endif
    return true;
}
namespace
{
// Condition and rank diagnostics on wide lead fields need only the spectrum, not either matrix of vectors.
Vector<double> singular_values(MatrixView<const double> a)
{
    const auto k = std::min(a.extent(0), a.extent(1));
    if (k == 0) {
        return {};
    }
    if (!std::in_range<int>(a.extent(0)) || !std::in_range<int>(a.extent(1)) || !as_eigen(a).allFinite()) {
        throw std::invalid_argument("Invalid matrix for singular value computation");
    }
    Vector<double> values(k);
#ifdef MNE_USE_LAPACK
    Dense<double> input = as_eigen(a);
    char job = 'N';
    int rows = static_cast<int>(a.extent(0)), cols = static_cast<int>(a.extent(1)), one = 1;
    double unusedU = 0.0, unusedVt = 0.0;
    const bool ok = with_workspace<double>([&](double* work, int* length, int* status) {
        LAPACK_dgesvd(&job, &job, &rows, &cols, input.data(), &rows, values.data_handle(), &unusedU, &one, &unusedVt, &one, work, length, status);
    });
    if (!ok || !std::ranges::all_of(values.view(), [](double value) { return std::isfinite(value); })) {
        throw std::runtime_error("Singular value computation failed");
    }
#else
    const Eigen::JacobiSVD<Dense<double>> solver(as_eigen(a));
    if (solver.info() != Eigen::Success || !solver.singularValues().allFinite()) {
        throw std::runtime_error("Singular value computation failed");
    }
    std::copy_n(solver.singularValues().data(), k, values.data_handle());
#endif
    return values;
}
} // namespace
} // namespace linalg

double Linalg::getConditionNumber(MatrixView<const double> A, Vector<double>& s)
{
    s = linalg::singular_values(A);
    if (s.size() == 0 || s[0] == 0.0) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    const double smallest = s[s.size() - 1];
    return smallest == 0.0 ? std::numeric_limits<double>::infinity() : s[0] / smallest;
}

double Linalg::getConditionSlope(MatrixView<const double> A, Vector<double>& s)
{
    s = linalg::singular_values(A);
    if (s.size() == 0 || s[0] == 0.0) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    const double sum = std::accumulate(s.view().begin(), s.view().end(), 0.0);
    return s[0] / (sum / static_cast<double>(s.size()));
}

std::int32_t Linalg::rank(MatrixView<const double> A, double tol)
{
    const auto s = linalg::singular_values(A);
    if (s.size() == 0) {
        return 0;
    }
    const double threshold = tol * s[0];
    return static_cast<std::int32_t>(std::ranges::count_if(s.view(), [threshold](double value) { return value > threshold; }));
}

// Instantiate the class as a unit: MSVC cannot match the constrained members individually (C3190).
#define MNE_INSTANTIATE_MATH(T)                                                                                                                                                                           \
    template class Matrix<T>;                                                                                                                                                                             \
    template MATHSHARED_EXPORT bool linalg::matrix_product<T>(MatrixView<const T>, MatrixView<const T>, MatrixView<T>) noexcept MNE_NONBLOCKING;                                                          \
    template MATHSHARED_EXPORT bool linalg::matrix_vector_product<T>(MatrixView<const T>, VectorView<const T>, VectorView<T>) noexcept MNE_NONBLOCKING;                                                   \
    template MATHSHARED_EXPORT T linalg::dot<T>(VectorView<const T>, VectorView<const T>) noexcept MNE_NONBLOCKING;                                                                                       \
    template MATHSHARED_EXPORT bool linalg::symmetric_matrix_rank_k_update<T>(T, MatrixView<const T>, MatrixView<T>, linalg::Triangle) noexcept MNE_NONBLOCKING;                                          \
    template MATHSHARED_EXPORT bool linalg::triangular_matrix_matrix_left_solve<T>(MatrixView<const T>, linalg::Triangle, linalg::Diagonal, MatrixView<const T>, MatrixView<T>) noexcept MNE_NONBLOCKING; \
    template MATHSHARED_EXPORT bool linalg::svd<T>(MatrixView<const T>, MatrixView<T>, VectorView<linalg::Real<T>>, MatrixView<T>);                                                                       \
    template MATHSHARED_EXPORT bool linalg::eigh<T>(MatrixView<const T>, VectorView<linalg::Real<T>>, MatrixView<T>);                                                                                     \
    template MATHSHARED_EXPORT bool linalg::generalized_eigh<T>(MatrixView<const T>, MatrixView<const T>, VectorView<linalg::Real<T>>, MatrixView<T>);                                                    \
    template MATHSHARED_EXPORT bool linalg::cholesky<T>(MatrixView<const T>, MatrixView<T>);

MNE_INSTANTIATE_MATH(float)
MNE_INSTANTIATE_MATH(double)
MNE_INSTANTIATE_MATH(std::complex<double>)
#undef MNE_INSTANTIATE_MATH
} // namespace mne
