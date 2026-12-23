//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_math_sdk.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Test the native C++23 SDK without any backend headers or libraries in the consumer.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/math/interop/span.h>
#include <mne/math/mne_math.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <utility>

using namespace mne;
using namespace mne::linalg;

class TestMathSdk
{
public:
    void storage()
    {
        Matrix<int> a(2, 3);
        a[1, 2] = 17;
        const auto view = std::as_const(a).view();
        MNE_VERIFY(reinterpret_cast<std::uintptr_t>(view.data_handle()) % 64 == 0);
        MNE_COMPARE(view.data_handle()[5], 17);
        auto b = a;
        b[1, 2] = 21;
        MNE_COMPARE((a[1, 2]), 17);
        a = std::move(b);
        MNE_COMPARE((a[1, 2]), 21);
        MNE_VERIFY(b.view().empty());
        MNE_VERIFY_THROWS_EXCEPTION(std::length_error, Matrix<double>(std::numeric_limits<std::size_t>::max(), 2));
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, SparseMatrix<int>(2, {1}, {0}, {0, 2, 1}));
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, SparseMatrix<int>(2, {1, 2}, {1, 1}, {0, 2}));
    }

    void kernels()
    {
        double data[]{1, 4, 2, 5, 3, 6};
        const auto buffer = std::span(data);
        const auto borrowed = interop::from_span(buffer, 2, 3, 1, 2);
        MNE_VERIFY(borrowed && borrowed->data_handle() == data);
        MNE_VERIFY(!interop::from_span(buffer, 2, 3, 3, 1));
        MNE_VERIFY(!interop::from_span(buffer, 2, 4, 1, 2));
        MNE_VERIFY(!interop::from_span(buffer, 2, std::numeric_limits<std::size_t>::max(), 1, 2));
        const MatrixView<const double> a = *borrowed;
        Vector<double> x(3), y(2);
        x[0] = 1;
        x[1] = -1;
        x[2] = 2;
        MNE_VERIFY(matrix_vector_product(a, x.view(), y.view()));
        MNE_COMPARE(y[0], 5.0);
        MNE_COMPARE(y[1], 11.0);
        MNE_COMPARE(dot(y.view(), y.view()), 146.0);
        Matrix<double> gram(2, 2);
        gram[0, 1] = -7;
        MNE_VERIFY(symmetric_matrix_rank_k_update(2.0, a, gram.view(), lower_triangle));
        MNE_COMPARE((gram[1, 0]), 64.0);
        MNE_COMPARE((gram[0, 1]), -7.0);
        MNE_VERIFY(!matrix_product(a, a, gram.view()));
        MNE_COMPARE((gram[1, 0]), 64.0);
        Matrix<double> result(2, 3), check(2, 3);
        gram[0, 1] = 0;
        MNE_VERIFY(triangular_matrix_matrix_left_solve(gram.view(), lower_triangle, explicit_diagonal, a, result.view()));
        MNE_VERIFY(matrix_product(gram.view(), result.view(), check.view()));
        for (std::size_t i = 0; i < check.size(); ++i) {
            MNE_VERIFY(std::abs(check.data_handle()[i] - data[i]) < 1e-12);
        }
        gram[1, 1] = 0;
        MNE_VERIFY(!triangular_matrix_matrix_left_solve(gram.view(), upper_triangle, explicit_diagonal, a, result.view()));
        MNE_VERIFY(triangular_matrix_matrix_left_solve(gram.view(), upper_triangle, implicit_unit_diagonal, a, result.view()));
        MNE_COMPARE((result[1, 2]), 6.0);
    }

    void offlineProducts()
    {
        Matrix<float> a(2, 3);
        a[1, 0] = 4;
        a[1, 2] = 3;
        const auto product = (a + a - a) * a.transpose();
        MNE_COMPARE((product[1, 1]), 25.0f);
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, static_cast<void>(a * a));
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, static_cast<void>(a - product));
    }

    template<typename T>
    void realFactors()
    {
        Matrix<T> a(2, 2), b(2, 2), vectors(2, 2), vt(2, 2);
        Vector<T> spectrum(2);
        const T tolerance = 32 * std::numeric_limits<T>::epsilon();
        a[0, 0] = 4;
        a[1, 1] = 9;
        b[0, 0] = 2;
        b[1, 1] = 3;
        MNE_VERIFY(svd(a.view(), vectors.view(), spectrum.view(), vt.view()));
        MNE_VERIFY(std::abs(spectrum[0] - 9) < tolerance && std::abs(spectrum[1] - 4) < tolerance);
        MNE_VERIFY(eigh(a.view(), spectrum.view(), vectors.view()));
        MNE_VERIFY(std::abs(spectrum[0] - 4) < tolerance && std::abs(spectrum[1] - 9) < tolerance);
        MNE_VERIFY(generalized_eigh(a.view(), b.view(), spectrum.view(), vectors.view()));
        MNE_VERIFY(std::abs(spectrum[0] - 2) < tolerance && std::abs(spectrum[1] - 3) < tolerance);
        MNE_VERIFY(cholesky(a.view(), vectors.view()));
        MNE_VERIFY((vectors[0, 0] == 2 && vectors[1, 1] == 3));
        MNE_VERIFY((a[0, 0] == 4 && a[1, 1] == 9 && b[1, 1] == 3));
    }

    void singleAndDouble()
    {
        realFactors<float>();
        realFactors<double>();
    }

    void complexFactors()
    {
        using C = std::complex<double>;
        Matrix<C> a(2, 2), b(2, 2), vectors(2, 2), l(2, 2);
        Vector<double> values(2);
        a[0, 0] = a[1, 1] = b[0, 0] = b[1, 1] = 2;
        a[0, 1] = C{0, 1};
        a[1, 0] = C{0, -1};
        b[0, 1] = b[1, 0] = 1;
        l[0, 1] = 99;
        MNE_VERIFY(cholesky(a.view(), l.view()));
        MNE_VERIFY((std::abs(l[0, 1]) == 0));
        MNE_VERIFY((std::abs(l[1, 0] * std::conj(l[0, 0]) - a[1, 0]) < 1e-12));
        MNE_VERIFY(eigh(a.view(), values.view(), vectors.view()));
        MNE_VERIFY(std::abs(values[0] - 1.0) < 1e-12 && std::abs(values[1] - 3.0) < 1e-12);
        MNE_VERIFY(generalized_eigh(a.view(), b.view(), values.view(), vectors.view()));
        const auto av = a * vectors;
        const auto bv = b * vectors;
        for (std::size_t j = 0; j < 2; ++j) {
            const double expected = (4.0 + (j == 0 ? -1 : 1) * std::sqrt(7.0)) / 3.0;
            MNE_VERIFY(std::abs(values[j] - expected) < 1e-12);
            for (std::size_t i = 0; i < 2; ++i) {
                MNE_VERIFY((std::abs(av[i, j] - expected * bv[i, j]) < 1e-12));
            }
            MNE_VERIFY((std::abs(std::conj(vectors[0, j]) * bv[0, j] + std::conj(vectors[1, j]) * bv[1, j] - 1.0) < 1e-12));
        }
        b[0, 0] = -1;
        MNE_VERIFY(!cholesky(b.view(), l.view()));
        MNE_VERIFY(!generalized_eigh(a.view(), b.view(), values.view(), vectors.view()));
        a[0, 1] = 0;
        MNE_VERIFY(!eigh(a.view(), values.view(), vectors.view()));
    }

    void complexThinSvd()
    {
        using C = std::complex<double>;
        Matrix<C> a(2, 3), u(2, 2), vt(2, 3);
        Vector<double> s(2);
        a[0, 2] = C{3, 4};
        a[1, 0] = C{0, -2};
        MNE_VERIFY(svd(a.view(), u.view(), s.view(), vt.view()));
        MNE_VERIFY(std::abs(s[0] - 5.0) < 1e-12 && std::abs(s[1] - 2.0) < 1e-12);
        for (std::size_t i = 0; i < 2; ++i) {
            for (std::size_t j = 0; j < 3; ++j) {
                MNE_VERIFY((std::abs(u[i, 0] * s[0] * vt[0, j] + u[i, 1] * s[1] * vt[1, j] - a[i, j]) < 1e-12));
            }
        }
        a[1, 1] = std::numeric_limits<double>::quiet_NaN();
        MNE_VERIFY(!svd(a.view(), u.view(), s.view(), vt.view()));
    }
};

MNE_TEST_MAIN(TestMathSdk, MNE_TEST(storage), MNE_TEST(kernels), MNE_TEST(offlineProducts), MNE_TEST(singleAndDouble), MNE_TEST(complexFactors), MNE_TEST(complexThinSvd))
