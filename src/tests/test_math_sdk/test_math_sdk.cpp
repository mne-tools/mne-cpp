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

#include <mne/math/math.h>
#include "../common/mne_test.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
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
        const auto borrowed = mne::checked_matrix_view(buffer, 2, 3, 1, 2);
        MNE_VERIFY(borrowed && borrowed->data_handle() == data);
        MNE_VERIFY(!mne::checked_matrix_view(buffer, 2, 3, 3, 1));
        MNE_VERIFY(!mne::checked_matrix_view(buffer, 2, 4, 1, 2));
        MNE_VERIFY(!mne::checked_matrix_view(buffer, 2, std::numeric_limits<std::size_t>::max(), 1, 2));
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

    void rankAndPseudoinverse()
    {
        Matrix<double> a(2, 3);
        MNE_COMPARE(Linalg::rank(a.view()), 0);

        // Only singular values strictly above the relative cutoff count.
        a[0, 0] = 8;
        a[1, 1] = 2;
        MNE_COMPARE(Linalg::rank(a.view(), 0.25), 1);
        MNE_COMPARE(Linalg::rank(a.view(), 0.125), 2);

        const auto inverse = Linalg::pinv(a.view());
        MNE_VERIFY(inverse.extent(0) == 3 && inverse.extent(1) == 2);
        for (std::size_t j = 0; j < 2; ++j) {
            for (std::size_t i = 0; i < 3; ++i) {
                const double expected = i == j ? 1.0 / a[j, j] : 0.0;
                MNE_VERIFY((std::abs(inverse[i, j] - expected) < 1e-12));
            }
        }

        const Matrix<double> empty(3, 0);
        const auto emptyInverse = Linalg::pinv(empty.view());
        MNE_VERIFY(emptyInverse.extent(0) == 0 && emptyInverse.extent(1) == 3);
    }

    void rectangularBlocks()
    {
        // Two 2 x 3 blocks, stored by column.
        const double data[]{1, 7, 2, 8, 3, 9, 4, 10, 5, 11, 6, 12};
        const MatrixView<const double> a(data, 2, 6);
        const auto blocks = Linalg::make_block_diag(a, 3);
        MNE_VERIFY(blocks.extent(0) == 4 && blocks.extent(1) == 6);
        MNE_VERIFY(std::ranges::equal(blocks.outer_starts(), std::array{0, 2, 4, 6, 8, 10, 12}));
        MNE_VERIFY(std::ranges::equal(blocks.inner_indices(), std::array{0, 1, 0, 1, 0, 1, 2, 3, 2, 3, 2, 3}));
        MNE_VERIFY(std::ranges::equal(blocks.values(), data));

        for (const int n : {0, -3, 4, 7}) {
            const auto invalid = Linalg::make_block_diag(a, n);
            MNE_VERIFY(invalid.extent(0) == 0 && invalid.extent(1) == 0);
        }
    }

    void invalidColumnKeys()
    {
        std::array keys{2.0, 1.0};
        std::array columns{10.0, 40.0, 20.0, 50.0, 30.0, 60.0};
        const auto originalKeys = keys;
        const auto originalColumns = columns;
        const MatrixView<double> matrix(columns.data(), 2, 3);
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, Linalg::sort<double>(keys, matrix, false));
        MNE_COMPARE(keys, originalKeys);
        MNE_COMPARE(columns, originalColumns);
    }

    void simplexMinimum()
    {
        // f(x, y) = 1 + (x - 2)^2 + (y + 3)^2 has a unique minimum at (2, -3).
        Matrix<double> vertices(3, 2);
        vertices[1, 0] = 1;
        vertices[2, 1] = 1;
        Vector<double> values(3);
        values[0] = 14;
        values[1] = 11;
        values[2] = 21;
        int calls = 0;
        const auto cost = [&calls](std::span<const double> x) {
            ++calls;
            return 1 + (x[0] - 2) * (x[0] - 2) + (x[1] + 3) * (x[1] + 3);
        };
        int evaluations = -1;
        MNE_VERIFY(SimplexAlgorithm::simplex_minimize<double>(vertices, values, 1e-12, 0.0, cost, 500, evaluations));
        MNE_COMPARE(evaluations, calls);
        const auto best = std::ranges::min_element(values.view()) - values.view().begin();
        MNE_VERIFY((std::hypot(vertices[best, 0] - 2, vertices[best, 1] + 3) < 1e-5));
        MNE_VERIFY(std::abs(values[best] - 1) < 1e-10);
    }

    void simplexReports()
    {
        float buffer[] = {0, 1, 0, 0, 0, 1};
        MatrixView<float> vertices(buffer, 3, 2);
        float values[] = {14, 11, 21};
        auto cost = [](std::span<const float> x) {
            return 1 + (x[0] - 2) * (x[0] - 2) + (x[1] + 3) * (x[1] + 3);
        };
        int reports = 0;
        bool initial = false, expanded = false;
        auto report = [&](int loop, std::span<const float> x, double low, double high, double distance) {
            ++reports;
            if (loop == 0)
                initial = x.size() == 2 && x[0] == 0 && x[1] == 0 && low == -1 && high == -1 && distance == 0;
            if (loop == 2)
                expanded = x[0] == 1.5f && x[1] == -2 && low == 2.25 && high == 14 && std::abs(distance - std::sqrt(2.0)) < 1e-12;
            return false; // The initial announcement is informational; the next report cancels.
        };
        int evaluations = -1;
        MNE_VERIFY(!SimplexAlgorithm::simplex_minimize<float>(vertices, values, 1e-5f, 1e-4f, cost, 500, evaluations, 1, report));
        MNE_VERIFY(initial && expanded);
        MNE_COMPARE(reports, 2);
        MNE_COMPARE(evaluations, 2);
        MNE_COMPARE(buffer[2], 1.5f);
        MNE_COMPARE(buffer[5], -2.0f);
        MNE_COMPARE(values[2], 2.25f); // Not moved to row zero, even on cancellation.
    }

    void simplexBudgetAndCollapse()
    {
        float buffer[] = {0, 2, 0, 0, 0, 2};
        MatrixView<float> vertices(buffer, 3, 2);
        std::array<float, 3> values{1, 2, 2};
        int evaluations = -1;
        int calls = 0;
        auto plateau = [&](std::span<const float> x) {
            ++calls;
            return x[0] == 0 && x[1] == 0 ? 1.0f : 2.0f;
        };
        // A rejected reflection and contraction trigger a complete shrink before the budget check.
        MNE_VERIFY(!SimplexAlgorithm::simplex_minimize<float>(vertices, values, 1e-5f, 0.0f, plateau, 1, evaluations));
        MNE_COMPARE(evaluations, 4);
        MNE_COMPARE(calls, 4);
        MNE_COMPARE(buffer[1], 1.0f);
        MNE_COMPARE(buffer[5], 1.0f);

        // All-zero costs cannot meet the relative criterion. The spatial check starts on iteration six.
        values.fill(0);
        auto zero = [](std::span<const float>) {
            return 0.0f;
        };
        MNE_VERIFY(SimplexAlgorithm::simplex_minimize<float>(vertices, values, 1e-5f, 2.0f, zero, 20, evaluations));
        MNE_COMPARE(evaluations, 10);
    }

    void simplexInvalidShape()
    {
        std::array<double, 6> buffer{0, 1, 0, 0, 0, 1};
        std::array<double, 3> values{3, 2, 1};
        const auto original = buffer;
        const auto costs = values;
        int evaluations = -1;
        int calls = 0;
        auto cost = [&](std::span<const double>) {
            return ++calls;
        };
        for (const auto vertices : {MatrixView<double>(buffer.data(), 2, 1), MatrixView<double>(buffer.data(), 2, 2)}) {
            MNE_VERIFY(!SimplexAlgorithm::simplex_minimize<double>(vertices, std::span(values).first(2), 1e-5, 0.0, cost, 10, evaluations));
            MNE_COMPARE(evaluations, 0);
        }
        const MatrixView<double> vertices(buffer.data(), 3, 2);
        MNE_VERIFY(!SimplexAlgorithm::simplex_minimize<double>(vertices, std::span(values).first(2), 1e-5, 0.0, cost, 10, evaluations));
        MNE_COMPARE(calls, 0);
        MNE_COMPARE(buffer, original);
        MNE_COMPARE(values, costs);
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

    void readableFormulas()
    {
        // Two centred channels: [-1, 0, 1] and [-2, 1, 1].
        Matrix<double> x(2, 3);
        x[0, 0] = -1;
        x[0, 2] = 1;
        x[1, 0] = -2;
        x[1, 1] = x[1, 2] = 1;
        const auto covariance = x * x.T() / 2;
        MNE_VERIFY((covariance[0, 0] == 1 && covariance[1, 1] == 3));
        MNE_VERIFY((covariance[0, 1] == 1.5 && covariance[1, 0] == 1.5));

        Vector<double> weights(3), observed(2);
        weights[0] = 2;
        weights[1] = -1;
        weights[2] = 3;
        observed[0] = 5;
        observed[1] = 1;
        const auto residual = observed - x * weights;
        MNE_VERIFY(residual[0] == 4 && residual[1] == 3);
        MNE_COMPARE(residual.norm(), 5.0);
        auto step = -0.5 * (x.T() * residual);
        MNE_VERIFY(step[0] == 5 && step[1] == -1.5 && step[2] == -3.5);
        const auto midpoint = (weights + (weights - step)) / 2;
        MNE_VERIFY(midpoint[0] == -0.5 && midpoint[1] == -0.25 && midpoint[2] == 4.75);
        weights += -step;
        weights -= step * 0.5;
        MNE_VERIFY(weights[0] == -5.5 && weights[1] == 1.25 && weights[2] == 8.25);

        auto update = 2 * x;
        update += x;
        update -= x;
        update /= 2;
        const auto delta = update + (-x);
        MNE_VERIFY((delta[1, 0] == 0 && delta[0, 2] == 0 && x[1, 0] == -2));
        MNE_VERIFY_THROWS_EXCEPTION(std::domain_error, update /= 0.0);
        MNE_VERIFY_THROWS_EXCEPTION(std::domain_error, step /= 0.0);
        MNE_VERIFY((update[1, 0] == -2 && step[0] == 5));
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, static_cast<void>(x * observed));
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, step += observed);
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, update += x.T());
        const Matrix<double> empty(2, 0);
        const auto zero = empty * Vector<double>{};
        MNE_VERIFY(zero.size() == 2 && zero[0] == 0 && zero[1] == 0);
    }

    void complexTranspose()
    {
        using C = std::complex<double>;
        Matrix<C> x(2, 1);
        x[0, 0] = C{0, 1};
        x[1, 0] = C{1, 2};
        const auto bilinear = x.T() * x;
        const auto gram = x * x.H();
        MNE_VERIFY((bilinear[0, 0] == C(-4, 4)));
        MNE_VERIFY((gram[0, 0] == C(1) && gram[1, 1] == C(5)));
        MNE_VERIFY((gram[0, 1] == C(2, 1) && gram[1, 0] == C(2, -1)));
        const auto rotated = (C{0, 1} * x) / 2;
        MNE_VERIFY((rotated[1, 0] == C(-1, 0.5) && x[1, 0] == C(1, 2)));
        MNE_VERIFY(std::abs(x.norm() - std::sqrt(6.0)) < 1e-14);
        for (const double scale : {1e-200, 1e200}) {
            MNE_VERIFY(std::abs((x * scale).norm() / scale - std::sqrt(6.0)) < 1e-14);
        }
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

MNE_TEST_MAIN(TestMathSdk, MNE_TEST(storage), MNE_TEST(kernels), MNE_TEST(rankAndPseudoinverse), MNE_TEST(rectangularBlocks), MNE_TEST(invalidColumnKeys), MNE_TEST(simplexMinimum), MNE_TEST(simplexReports), MNE_TEST(simplexBudgetAndCollapse), MNE_TEST(simplexInvalidShape), MNE_TEST(offlineProducts), MNE_TEST(readableFormulas), MNE_TEST(complexTranspose), MNE_TEST(singleAndDouble), MNE_TEST(complexFactors), MNE_TEST(complexThinSvd))
