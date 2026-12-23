//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     linalg.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    Jacobi-SVD condition metrics, block-diagonal sparse builder and xyz reduction.
 *
 * Implements the static helpers declared in @ref linalg.h. Conditioning
 * is derived from the singular values returned by
 * @c Eigen::JacobiSVD: the classical condition number is
 * @f$\kappa = \sigma_{max}/\sigma_{min}@f$, while the condition slope is
 * the least-squares slope of the log-singular-value spectrum, which is
 * a more informative diagnostic for the rapidly decaying spectra typical
 * of MEG/EEG gain matrices.
 *
 * The block-diagonal builder walks each dense input block once and emits
 * an @c Eigen::SparseMatrix via @c setFromTriplets, giving a single
 * @c O(\\sum nnz_k log nnz_k) construction even for the thousands of 3x3
 * blocks produced by free-orientation source spaces. @c combine_xyz
 * collapses a row of free-orientation components into per-source
 * squared magnitudes by reusing the same block-diagonal layout.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "linalg.h"
#include "mne_math.h"
#include "private/eigen_bridge.h"

#include <mne/base/thread_pool.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Eigen>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdio>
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

VectorXd Linalg::combine_xyz(const VectorXd& vec)
{
    if (vec.size() % 3 != 0) {
        return VectorXd();
    }

    MatrixXd tmp = MatrixXd(vec.transpose());
    Eigen::SparseMatrix<double> s = make_block_diag(tmp, 3);

    Eigen::SparseMatrix<double> sC = s * s.transpose();
    VectorXd comb(sC.rows());

    for (std::int32_t i = 0; i < sC.rows(); ++i)
        comb[i] = sC.coeff(i, i);

    return comb;
}

//=============================================================================================================

namespace
{

// Blocks the parallel routines split their work into; independent of the core count, so that results are reproducible
constexpr Index kBlocks = 8;

Linalg::ThinSvd direct_svd(const MatrixXd& a)
{
    Linalg::ThinSvd result;
    const Index k = std::min(a.rows(), a.cols());
    result.U.resize(a.rows(), k);
    result.V.resize(k, a.cols());
    result.singularValues.resize(k);
    if (k && !linalg::svd(interop::from_eigen(a), interop::from_eigen(result.U), {result.singularValues.data(), static_cast<std::size_t>(k)}, interop::from_eigen(result.V))) {
        throw std::runtime_error("Thin singular value decomposition failed");
    }
    result.V.transposeInPlace();
    return result;
}

// Thin SVD of a matrix with at least as many rows as columns
Linalg::ThinSvd thin_svd_tall(const MatrixXd& A)
{
    const Index m = A.rows();
    const Index n = A.cols();
    ThreadPool& pool = ThreadPool::global();
    // Each block must hold at least two square factors' worth of rows to pay for the extra reduction
    // A fixed number of blocks, not one per core, so every machine computes the same result
    const Index blocks = std::min<Index>(kBlocks, n > 0 ? m / (2 * n) : 1);

    if (blocks < 2 || m * n < 1000000) {
        return direct_svd(A);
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
    Linalg::ThinSvd result = direct_svd(R);

    // The columns of W are independent, so the reduction's orthogonal factor is applied block by block in parallel
    MatrixXd W = MatrixXd::Zero(blocks * n, n);
    W.topRows(n) = result.U;
    pool.parallel_for(0, static_cast<std::size_t>(blocks), [&](std::size_t b) {
        const Index first = static_cast<Index>(b) * n / blocks;
        const Index last = (static_cast<Index>(b) + 1) * n / blocks;
        auto columns = W.middleCols(first, last - first);
        columns.applyOnTheLeft(top.householderQ());
    });

    result.U.resize(m, n);
    pool.parallel_for(0, static_cast<std::size_t>(blocks), [&](std::size_t b) {
        const Index rows = starts[b + 1] - starts[b];
        MatrixXd Y = MatrixXd::Zero(rows, n);
        Y.topRows(n) = W.middleRows(static_cast<Index>(b) * n, n);
        Y.applyOnTheLeft(local[b].householderQ());
        result.U.middleRows(starts[b], rows) = Y;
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

Linalg::ThinSvd Linalg::thin_svd(const MatrixXd& A)
{
    if (A.rows() >= A.cols())
        return thin_svd_tall(A);
    ThinSvd transposed = thin_svd_tall(A.transpose());
    std::swap(transposed.U, transposed.V);
    return transposed;
}

//=============================================================================================================

MatrixXd Linalg::parallel_gram(const MatrixXd& A)
{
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
    return sum.selfadjointView<Lower>();
}

//=============================================================================================================

MatrixXd Linalg::parallel_product(const MatrixXd& A, const MatrixXd& B)
{
    ThreadPool& pool = ThreadPool::global();
    // Below a few million multiply-adds the hand-over costs more than it saves
    const Index blocks = A.rows() * A.cols() * B.cols() < 4000000
        ? 1
        : std::min<Index>(kBlocks, B.cols());
    if (blocks < 2)
        return A * B;
    MatrixXd C(A.rows(), B.cols());
    pool.parallel_for(0, static_cast<std::size_t>(blocks), [&](std::size_t b) {
        const Index first = static_cast<Index>(b) * B.cols() / blocks;
        const Index last = (static_cast<Index>(b) + 1) * B.cols() / blocks;
        C.middleCols(first, last - first).noalias() = A * B.middleCols(first, last - first);
    });
    return C;
}

//=============================================================================================================

double Linalg::getConditionNumber(const MatrixXd& A,
                                  VectorXd& s)
{
    JacobiSVD<MatrixXd> svd(A);
    s = svd.singularValues();

    double c = s.maxCoeff() / s.minCoeff();

    return c;
}

//=============================================================================================================

double Linalg::getConditionSlope(const MatrixXd& A,
                                 VectorXd& s)
{
    JacobiSVD<MatrixXd> svd(A);
    s = svd.singularValues();

    double c = s.maxCoeff() / s.mean();

    return c;
}

//=============================================================================================================

void Linalg::get_whitener(MatrixXd& A,
                          bool pca,
                          const std::string& /*ch_type*/,
                          VectorXd& eig,
                          MatrixXd& eigvec)
{
    // Eigenvalues come in ascending order; for a symmetric matrix they are the singular values up to sign
    eig.resize(A.rows());
    eigvec.resize(A.rows(), A.rows());
    if (!linalg::eigh(interop::from_eigen(A), {eig.data(), static_cast<std::size_t>(eig.size())}, interop::from_eigen(eigvec))) {
        throw std::runtime_error("Covariance eigendecomposition failed");
    }
    eigvec.transposeInPlace();

    const double threshold = 1e-8 * eig.cwiseAbs().maxCoeff();
    const auto rnk = static_cast<std::int32_t>((eig.array().abs() > threshold).count());
    eig.head(eig.size() - rnk).setZero();

    if (pca) {
        eigvec = eigvec.bottomRows(rnk).eval(); // eval: resizing eigvec frees the rows being read
    }
}

//=============================================================================================================

VectorXi Linalg::intersect(const VectorXi& v1,
                           const VectorXi& v2,
                           VectorXi& idx_sel)
{
    std::vector<int> tmp;

    std::vector<std::pair<int, int>> t_vecIntIdxValue;

    for (std::int32_t i = 0; i < v1.size(); ++i)
        tmp.push_back(v1[i]);

    std::vector<int>::iterator it;
    for (std::int32_t i = 0; i < v2.size(); ++i) {
        it = std::search(tmp.begin(), tmp.end(), &v2[i], &v2[i] + 1);
        if (it != tmp.end())
            t_vecIntIdxValue.push_back(std::pair<int, int>(v2[i], static_cast<int>(it - tmp.begin())));
    }

    std::sort(t_vecIntIdxValue.begin(), t_vecIntIdxValue.end(), Linalg::compareIdxValuePairSmallerThan<int>);

    VectorXi p_res(t_vecIntIdxValue.size());
    idx_sel = VectorXi(t_vecIntIdxValue.size());

    for (std::uint32_t i = 0; i < t_vecIntIdxValue.size(); ++i) {
        p_res[i] = t_vecIntIdxValue[i].first;
        idx_sel[i] = t_vecIntIdxValue[i].second;
    }

    return p_res;
}

//=============================================================================================================

Eigen::SparseMatrix<double> Linalg::make_block_diag(const MatrixXd& A,
                                                    std::int32_t n)
{
    const auto ma = static_cast<std::int32_t>(A.rows());
    const auto na = static_cast<std::int32_t>(A.cols());
    float bdn = static_cast<float>(na) / n;

    if (bdn != std::floor(bdn)) {
        return Eigen::SparseMatrix<double>();
    }

    typedef Eigen::Triplet<double> T;
    std::vector<T> tripletList;
    tripletList.reserve(static_cast<size_t>(bdn * ma * n));

    for (std::int32_t i = 0; i < static_cast<std::int32_t>(bdn); ++i) {
        std::int32_t current_col = i * n;
        std::int32_t current_row = i * ma;

        for (std::int32_t r = 0; r < ma; ++r)
            for (std::int32_t c = 0; c < n; ++c)
                tripletList.push_back(T(r + current_row, c + current_col, A(r, c + current_col)));
    }

    Eigen::SparseMatrix<double> bd(static_cast<int>(std::floor(ma * bdn + 0.5f)), na);
    bd.setFromTriplets(tripletList.begin(), tripletList.end());

    return bd;
}

//=============================================================================================================

std::int32_t Linalg::rank(const MatrixXd& A,
                          double tol)
{
    JacobiSVD<MatrixXd> t_svdA(A);
    VectorXd s = t_svdA.singularValues();
    double t_dMax = s.maxCoeff();
    t_dMax *= tol;
    std::int32_t sum = 0;
    for (std::int32_t i = 0; i < s.size(); ++i)
        sum += s[i] > t_dMax ? 1 : 0;
    return sum;
}
