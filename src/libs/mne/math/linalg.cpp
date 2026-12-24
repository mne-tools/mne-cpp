//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     linalg.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    Dense products, thin SVD, whitening, sparse block assembly and source reductions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "linalg.h"
#include "linalg_kernels.h"
#include "private/eigen_bridge.h"

#include <mne/base/thread_pool.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/QR>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

mne::Vector<double> Linalg::combine_xyz(VectorView<const double> vec)
{
    if (vec.size() % 3 != 0) {
        return {};
    }
    mne::Vector<double> result(vec.size() / 3);
    for (std::size_t i = 0; i < result.size(); ++i) {
        const double x = vec[3 * i], y = vec[3 * i + 1], z = vec[3 * i + 2];
        result[i] = x * x + y * y + z * z;
    }
    return result;
}

//=============================================================================================================

namespace
{

// Blocks the parallel routines split their work into; independent of the core count, so that results are reproducible
constexpr Index kBlocks = 8;

Linalg::ThinSvd direct_svd(MatrixView<const double> a)
{
    const auto k = std::min(a.extent(0), a.extent(1));
    Linalg::ThinSvd result{mne::Vector<double>(k), mne::Matrix<double>(a.extent(0), k), mne::Matrix<double>(k, a.extent(1))};
    if (k && !linalg::svd(a, result.U.view(), result.singularValues.view(), result.V.view())) {
        throw std::runtime_error("Thin singular value decomposition failed");
    }
    result.V = result.V.transpose();
    return result;
}

// Thin SVD of a matrix with at least as many rows as columns
Linalg::ThinSvd thin_svd_tall(MatrixView<const double> input)
{
    const auto A = detail::as_eigen(input);
    const Index m = A.rows();
    const Index n = A.cols();
    ThreadPool& pool = ThreadPool::global();
    // Each block must hold at least two square factors' worth of rows to pay for the extra reduction
    // A fixed number of blocks, not one per core, so every machine computes the same result
    const Index blocks = std::min<Index>(kBlocks, n > 0 ? m / (2 * n) : 1);

    if (blocks < 2 || m * n < 1000000) {
        return direct_svd(input);
    }

    std::vector<Index> starts(static_cast<std::size_t>(blocks) + 1);
    for (Index b = 0; b <= blocks; ++b)
        starts[static_cast<std::size_t>(b)] = b * m / blocks;

    std::vector<HouseholderQR<MatrixXd>> local(static_cast<std::size_t>(blocks));
    MatrixXd stacked(blocks * n, n);
    pool.parallel_for(0, static_cast<std::size_t>(blocks), [&](std::size_t b) {
        const Index rows = starts[b + 1] - starts[b];
        local[b].compute(A.middleRows(starts[b], rows));
        stacked.middleRows(static_cast<Index>(b) * n, n) =
            local[b].matrixQR().topRows(n).triangularView<Upper>().toDenseMatrix();
    });

    const HouseholderQR<MatrixXd> top(stacked);
    const MatrixXd R = top.matrixQR().topRows(n).triangularView<Upper>();
    Linalg::ThinSvd result = direct_svd(MatrixView<const double>(R.data(), n, n));

    // The columns of W are independent, so the reduction's orthogonal factor is applied block by block in parallel
    MatrixXd W = MatrixXd::Zero(blocks * n, n);
    W.topRows(n) = detail::as_eigen(result.U.view());
    pool.parallel_for(0, static_cast<std::size_t>(blocks), [&](std::size_t b) {
        const Index first = static_cast<Index>(b) * n / blocks;
        const Index last = (static_cast<Index>(b) + 1) * n / blocks;
        auto columns = W.middleCols(first, last - first);
        columns.applyOnTheLeft(top.householderQ());
    });

    result.U = mne::Matrix<double>(input.extent(0), input.extent(1));
    pool.parallel_for(0, static_cast<std::size_t>(blocks), [&](std::size_t b) {
        const Index rows = starts[b + 1] - starts[b];
        MatrixXd Y = MatrixXd::Zero(rows, n);
        Y.topRows(n) = W.middleRows(static_cast<Index>(b) * n, n);
        Y.applyOnTheLeft(local[b].householderQ());
        detail::as_eigen(result.U.view()).middleRows(starts[b], rows) = Y;
    });
    return result;
}

} // namespace

//=============================================================================================================

mne::Matrix<double> Linalg::pinv(MatrixView<const double> a)
{
    const auto rows = a.extent(0);
    const auto cols = a.extent(1);
    const auto k = std::min(rows, cols);
    mne::Matrix<double> result(cols, rows);
    if (k == 0) {
        return result;
    }
    mne::Matrix<double> u(rows, k), vt(k, cols);
    mne::Vector<double> singular(k);
    if (!linalg::svd(a, u.view(), singular.view(), vt.view())) {
        throw std::runtime_error("Pseudoinverse SVD failed");
    }
    const double tolerance = std::numeric_limits<double>::epsilon() * static_cast<double>(std::max(rows, cols)) * singular[0];
    auto right = detail::as_eigen(vt.view());
    for (std::size_t i = 0; i < k; ++i) {
        right.row(static_cast<Index>(i)) *= singular[i] > tolerance ? 1.0 / singular[i] : 0.0;
    }
    detail::as_eigen(result.view()).noalias() = right.transpose() * detail::as_eigen(u.view()).transpose();
    return result;
}

//=============================================================================================================

Linalg::ThinSvd Linalg::thin_svd(MatrixView<const double> A)
{
    if (A.extent(0) >= A.extent(1))
        return thin_svd_tall(A);
    const MatrixXd tall = detail::as_eigen(A).transpose();
    ThinSvd transposed = thin_svd_tall(MatrixView<const double>(tall.data(), A.extent(1), A.extent(0)));
    std::swap(transposed.U, transposed.V);
    return transposed;
}

//=============================================================================================================

mne::Matrix<double> Linalg::parallel_gram(MatrixView<const double> input)
{
    const auto A = detail::as_eigen(input);
    const Index n = A.rows();
    // Below a few million multiply-adds the hand-over costs more than it saves
    const Index blocks = n * n * A.cols() < 8000000 ? 1 : std::min<Index>(kBlocks, A.cols());
    std::vector<MatrixXd> partial(static_cast<std::size_t>(blocks), MatrixXd::Zero(n, n));
    const auto update = [&](std::size_t b) {
        const Index first = static_cast<Index>(b) * A.cols() / blocks;
        const Index last = (static_cast<Index>(b) + 1) * A.cols() / blocks;
        partial[b].selfadjointView<Lower>().rankUpdate(A.middleCols(first, last - first));
    };
    if (blocks < 2) {
        update(0);
    } else {
        ThreadPool::global().parallel_for(0, static_cast<std::size_t>(blocks), update);
    }
    MatrixXd sum = std::move(partial.front());
    for (std::size_t b = 1; b < partial.size(); ++b) {
        sum.triangularView<Lower>() += partial[b];
    }
    mne::Matrix<double> result(input.extent(0), input.extent(0));
    detail::as_eigen(result.view()) = sum.selfadjointView<Lower>();
    return result;
}

//=============================================================================================================

mne::Matrix<double> Linalg::parallel_product(MatrixView<const double> left, MatrixView<const double> right)
{
    if (left.extent(1) != right.extent(0)) {
        throw std::invalid_argument("Incompatible product dimensions");
    }
    const auto A = detail::as_eigen(left);
    const auto B = detail::as_eigen(right);
    mne::Matrix<double> product(left.extent(0), right.extent(1));
    auto C = detail::as_eigen(product.view());
    ThreadPool& pool = ThreadPool::global();
    // Below a few million multiply-adds the hand-over costs more than it saves
    const Index blocks = A.rows() * A.cols() * B.cols() < 4000000
        ? 1
        : std::min<Index>(kBlocks, B.cols());
    if (blocks < 2) {
        C.noalias() = A * B;
        return product;
    }
    pool.parallel_for(0, static_cast<std::size_t>(blocks), [&](std::size_t b) {
        const Index first = static_cast<Index>(b) * B.cols() / blocks;
        const Index last = (static_cast<Index>(b) + 1) * B.cols() / blocks;
        C.middleCols(first, last - first).noalias() = A * B.middleCols(first, last - first);
    });
    return product;
}

//=============================================================================================================

void Linalg::get_whitener(MatrixView<const double> A, bool pca, const std::string& /*ch_type*/, mne::Vector<double>& eig, mne::Matrix<double>& eigvec)
{
    const auto n = A.extent(0);
    mne::Matrix<double> columns(n, n);
    mne::Vector<double> values(n);
    if (!linalg::eigh(A, values.view(), columns.view())) {
        throw std::runtime_error("Covariance eigendecomposition failed");
    }
    const double threshold = 1e-8 * std::max(std::abs(values[0]), std::abs(values[n - 1]));
    const auto retained = static_cast<std::size_t>(std::ranges::count_if(values.view(), [threshold](double x) { return std::abs(x) > threshold; }));
    std::fill_n(values.data_handle(), n - retained, 0.0);
    const auto rows = pca ? retained : n;
    eigvec = mne::Matrix<double>(rows, n);
    if (rows) {
        detail::as_eigen(eigvec.view()) = detail::as_eigen(columns.view()).rightCols(static_cast<Index>(rows)).transpose();
    }
    eig = std::move(values);
}

//=============================================================================================================

mne::Vector<int> Linalg::intersect(VectorView<const int> v1, VectorView<const int> v2, mne::Vector<int>& idx_sel)
{
    if (!std::in_range<int>(v1.size())) {
        throw std::length_error("Intersection indices exceed the supported range");
    }
    std::vector<IdxIntValue> matches;
    for (const int value : v2) {
        const auto it = std::ranges::find(v1, value);
        if (it != v1.end()) {
            matches.emplace_back(value, static_cast<int>(it - v1.begin()));
        }
    }
    std::ranges::sort(matches, {}, &IdxIntValue::second);
    mne::Vector<int> result(matches.size());
    idx_sel = mne::Vector<int>(matches.size());
    for (std::size_t i = 0; i < matches.size(); ++i) {
        result[i] = matches[i].first;
        idx_sel[i] = matches[i].second;
    }
    return result;
}

//=============================================================================================================

mne::SparseMatrix<double> Linalg::make_block_diag(MatrixView<const double> A, std::int32_t n)
{
    const auto rows = A.extent(0), cols = A.extent(1);
    if (n <= 0 || cols % static_cast<std::size_t>(n) != 0 || cols == 0) {
        return {0, {}, {}, {0}};
    }
    constexpr std::size_t limit = std::numeric_limits<int>::max();
    if (cols > limit || rows > limit / cols) {
        throw std::length_error("Block diagonal exceeds the CSC index range");
    }
    const auto width = static_cast<std::size_t>(n);
    // The column-major values are already in CSC order, including explicitly stored zeros.
    std::vector<double> values(A.size());
    std::vector<int> indices(A.size()), starts(cols + 1);
    for (std::size_t c = 0; c < cols; ++c) {
        const auto offset = rows * (c / width);
        starts[c] = static_cast<int>(rows * c);
        for (std::size_t r = 0; r < rows; ++r) {
            values[c * rows + r] = A[r, c];
            indices[c * rows + r] = static_cast<int>(offset + r);
        }
    }
    starts.back() = static_cast<int>(A.size());
    return {rows * (cols / width), std::move(values), std::move(indices), std::move(starts)};
}
