//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_math_numerics.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March, 2026
 * @brief    Tests for MNEMath utility class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/math/interop/eigen.h>
#include <mne/math/linalg.h>
#include <mne/math/numerics.h>
#include <mne/base/log.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdint>
#include <random>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * DECLARE CLASS TestMNEMath
 *
 * @brief The TestMNEMath class provides comprehensive tests for MNEMath functions.
 */
class TestMNEMath
{
public:
    TestMNEMath();

public:
    void initTestCase();

    // GCD tests (inspired by mne-python test_numerics.py pattern of known analytical results)
    void testGcd();

    // combine_xyz: combine 3D vector components
    void testCombineXyz();

    // Condition number and slope
    void testConditionNumber();
    void testConditionSlope();

    // Whitener
    void testGetWhitener();

    // Intersect
    void testIntersect();

    // issparse
    void testIsSparse();

    // make_block_diag
    void testMakeBlockDiag();

    // nchoose2
    void testNchoose2();

    // rank
    void testRank();

    // rescale (baseline correction) - inspired by mne-python test_numerics rescale tests
    void testRescaleMean();
    void testRescaleRatio();
    void testRescaleZscore();
    void testRescalePercent();
    void testRescaleInvalidMode();

    // sort
    void testSortAscending();
    void testSortDescending();
    void testSortWithMatrix();

    // sortrows
    void testSortrows();

    // log2
    void testLog2();

    // nchoose2 edge cases
    void testNchoose2EdgeCases();

    // histcounts
    void testHistcounts();

    // pinv (pseudo-inverse) - inspired by mne-python test_linalg.py _reg_pinv tests
    void testPinv();
    void testPinvRankDeficient();

    // thin_svd
    void testThinSvd_data();
    void testThinSvd();
    void testParallelProduct();
    void testParallelGram();

    void cleanupTestCase();

private:
    double m_dEpsilon;
};

//=============================================================================================================

TestMNEMath::TestMNEMath()
: m_dEpsilon(1e-6)
{
}

//=============================================================================================================

void TestMNEMath::initTestCase()
{
    Log::info("TestMNEMath: Starting MNEMath unit tests");
}

//=============================================================================================================

void TestMNEMath::testGcd()
{
    // Standard cases
    MNE_COMPARE(Numerics::gcd(12, 8), 4);
    MNE_COMPARE(Numerics::gcd(100, 75), 25);
    MNE_COMPARE(Numerics::gcd(17, 13), 1); // coprime
    MNE_COMPARE(Numerics::gcd(0, 5), 5);   // zero case
    MNE_COMPARE(Numerics::gcd(7, 7), 7);   // equal
    MNE_COMPARE(Numerics::gcd(1024, 512), 512);
    MNE_COMPARE(Numerics::gcd(48, 18), 6);
}

//=============================================================================================================

void TestMNEMath::testCombineXyz()
{
    // Input: [x1, y1, z1, x2, y2, z2] => output: [x1^2+y1^2+z1^2, x2^2+y2^2+z2^2]
    VectorXd vec(6);
    vec << 1.0, 2.0, 3.0, 4.0, 5.0, 6.0;

    VectorXd result = Linalg::combine_xyz(vec);
    MNE_COMPARE(result.size(), (Eigen::Index)2);

    // First entry: 1^2 + 2^2 + 3^2 = 14
    MNE_VERIFY(std::abs(result(0) - 14.0) < m_dEpsilon);
    // Second entry: 4^2 + 5^2 + 6^2 = 77
    MNE_VERIFY(std::abs(result(1) - 77.0) < m_dEpsilon);

    // Edge case: input size not multiple of 3 should return empty vector
    VectorXd badVec(5);
    badVec << 1.0, 2.0, 3.0, 4.0, 5.0;
    MNE_VERIFY(Linalg::combine_xyz(badVec).size() == 0);
}

//=============================================================================================================

void TestMNEMath::testConditionNumber()
{
    // Well-conditioned identity matrix => condition number = 1
    MatrixXd I = MatrixXd::Identity(3, 3);
    VectorXd s;
    double c = Linalg::getConditionNumber(I, s);
    MNE_VERIFY(std::abs(c - 1.0) < m_dEpsilon);
    MNE_COMPARE(s.size(), (Eigen::Index)3);

    // Ill-conditioned matrix
    MatrixXd A(2, 2);
    A << 1.0, 0.0,
        0.0, 1e-10;
    double c2 = Linalg::getConditionNumber(A, s);
    MNE_VERIFY(c2 > 1e9);
}

//=============================================================================================================

void TestMNEMath::testConditionSlope()
{
    MatrixXd I = MatrixXd::Identity(3, 3);
    VectorXd s;
    double c = Linalg::getConditionSlope(I, s);
    // For identity: max/mean = 1/1 = 1
    MNE_VERIFY(std::abs(c - 1.0) < m_dEpsilon);
}

//=============================================================================================================

void TestMNEMath::testGetWhitener()
{
    // Create a simple 3x3 symmetric positive definite matrix (covariance)
    const Matrix3d cov{{4.0, 2.0, 0.0}, {2.0, 3.0, 1.0}, {0.0, 1.0, 2.0}};

    VectorXd eig;
    MatrixXd eigvec;

    // Test without PCA
    MatrixXd covCopy = cov;
    Linalg::get_whitener(covCopy, false, "test", eig, eigvec);
    MNE_COMPARE(eig.size(), (Eigen::Index)3);
    MNE_COMPARE(eigvec.rows(), (Eigen::Index)3);
    MNE_COMPARE(eigvec.cols(), (Eigen::Index)3);

    // Test with PCA
    covCopy = cov;
    Linalg::get_whitener(covCopy, true, std::string("test"), eig, eigvec);
    MNE_COMPARE(eig.size(), (Eigen::Index)3);
    // PCA should keep rank(cov) eigenvectors
    MNE_VERIFY(eigvec.rows() <= 3);
    MNE_VERIFY(eigvec.rows() > 0);

    // Rank 2: PCA keeps the two eigenvectors of the non-zero eigenvalues (3 and 1), one per row
    MatrixXd rank2 = MatrixXd::Zero(3, 3);
    rank2.topLeftCorner(2, 2) << 2.0, 1.0, 1.0, 2.0;
    for (const bool useQString : {true, false}) {
        MatrixXd rank2Copy = rank2;
        if (useQString) {
            Linalg::get_whitener(rank2Copy, true, "test", eig, eigvec);
        } else {
            Linalg::get_whitener(rank2Copy, true, std::string("test"), eig, eigvec);
        }
        MNE_COMPARE(eigvec.rows(), Eigen::Index(2));
        MNE_COMPARE(eigvec.cols(), Eigen::Index(3));
        MNE_COMPARE(eig(0), 0.0);
        MNE_VERIFY((eigvec * rank2 * eigvec.transpose() - Vector2d(1.0, 3.0).asDiagonal().toDenseMatrix()).cwiseAbs().maxCoeff() < 1e-12);
    }
}

//=============================================================================================================

void TestMNEMath::testIntersect()
{
    VectorXi v1(5), v2(4);
    v1 << 1, 3, 5, 7, 9;
    v2 << 3, 5, 8, 9;

    VectorXi idx_sel;
    VectorXi result = Linalg::intersect(v1, v2, idx_sel);

    // Intersection should be {3, 5, 9}
    MNE_COMPARE(result.size(), (Eigen::Index)3);

    // Check all intersection values are present
    std::vector<int> res_vec(result.data(), result.data() + result.size());
    std::sort(res_vec.begin(), res_vec.end());
    MNE_COMPARE(res_vec[0], 3);
    MNE_COMPARE(res_vec[1], 5);
    MNE_COMPARE(res_vec[2], 9);

    // idx_sel should have same size
    MNE_COMPARE(idx_sel.size(), result.size());
}

//=============================================================================================================

void TestMNEMath::testIsSparse()
{
    // Sparse vector: more than half are zeros
    VectorXd sparse(10);
    sparse << 0, 0, 0, 0, 0, 0, 1.0, 0, 0, 0;
    MNE_VERIFY(Numerics::issparse({sparse.data(), static_cast<std::size_t>(sparse.size())}));

    // Dense vector: fewer than half are zeros
    VectorXd dense(10);
    dense << 1, 2, 3, 4, 5, 6, 7, 8, 9, 10;
    MNE_VERIFY(!Numerics::issparse({dense.data(), static_cast<std::size_t>(dense.size())}));

    // Exactly half zeros - should not be sparse (need > n/2)
    VectorXd half(4);
    half << 0, 0, 1, 1;
    MNE_VERIFY(!Numerics::issparse({half.data(), static_cast<std::size_t>(half.size())}));
}

//=============================================================================================================

void TestMNEMath::testMakeBlockDiag()
{
    // Create a 2x4 matrix => 2 blocks of size 2x2
    MatrixXd A(2, 4);
    A << 1, 2, 3, 4,
        5, 6, 7, 8;

    Eigen::SparseMatrix<double> bd = Linalg::make_block_diag(A, 2);

    // Should be 4x4 (2 blocks of 2x2 on the diagonal)
    MNE_COMPARE(bd.rows(), 4);
    MNE_COMPARE(bd.cols(), 4);

    // Check diagonal blocks
    MNE_VERIFY(std::abs(bd.coeff(0, 0) - 1.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(bd.coeff(0, 1) - 2.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(bd.coeff(1, 0) - 5.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(bd.coeff(1, 1) - 6.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(bd.coeff(2, 2) - 3.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(bd.coeff(2, 3) - 4.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(bd.coeff(3, 2) - 7.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(bd.coeff(3, 3) - 8.0) < m_dEpsilon);

    // Off-diagonal blocks should be zero
    MNE_VERIFY(std::abs(bd.coeff(0, 2)) < m_dEpsilon);
    MNE_VERIFY(std::abs(bd.coeff(2, 0)) < m_dEpsilon);
}

//=============================================================================================================

void TestMNEMath::testNchoose2()
{
    // n choose 2 = n*(n-1)/2
    MNE_COMPARE(Numerics::nchoose2(2), 1);
    MNE_COMPARE(Numerics::nchoose2(4), 6);
    MNE_COMPARE(Numerics::nchoose2(5), 10);
    MNE_COMPARE(Numerics::nchoose2(10), 45);
    MNE_COMPARE(Numerics::nchoose2(100), 4950);
}

//=============================================================================================================

void TestMNEMath::testRank()
{
    // Full rank 3x3
    MatrixXd A(3, 3);
    A << 1, 0, 0,
        0, 2, 0,
        0, 0, 3;
    MNE_COMPARE(Linalg::rank(A), (std::int32_t)3);

    // Rank deficient: last row is sum of first two
    MatrixXd B(3, 3);
    B << 1, 0, 0,
        0, 1, 0,
        1, 1, 0;
    MNE_COMPARE(Linalg::rank(B), (std::int32_t)2);

    // Zero matrix
    MatrixXd Z = MatrixXd::Zero(3, 3);
    MNE_COMPARE(Linalg::rank(Z), (std::int32_t)0);

    // Identity
    MatrixXd I = MatrixXd::Identity(5, 5);
    MNE_COMPARE(Linalg::rank(I), (std::int32_t)5);
}

//=============================================================================================================

void TestMNEMath::testRescaleMean()
{
    // Simple 2x10 data, baseline in first 3 columns
    MatrixXd data(2, 10);
    data.setOnes();
    data.row(0) *= 2.0;
    data.row(1) *= 4.0;

    RowVectorXf times(10);
    for (int i = 0; i < 10; ++i)
        times(i) = -0.3f + 0.1f * i; // -0.3 to 0.6

    std::pair<float, float> baseline(-0.3f, 0.0f);

    MatrixXd result = data;
    MNE_VERIFY(Numerics::rescale(interop::from_eigen(result), {times.data(), static_cast<std::size_t>(times.size())}, baseline, "mean"));

    // Mean baseline subtraction: data - mean(baseline) should give zeros for constant data
    for (int i = 0; i < result.cols(); ++i) {
        MNE_VERIFY(std::abs(result(0, i)) < m_dEpsilon);
        MNE_VERIFY(std::abs(result(1, i)) < m_dEpsilon);
    }
}

//=============================================================================================================

void TestMNEMath::testRescaleRatio()
{
    MatrixXd data(1, 10);
    data.setOnes();
    data *= 2.0;

    RowVectorXf times(10);
    for (int i = 0; i < 10; ++i)
        times(i) = -0.3f + 0.1f * i;

    std::pair<float, float> baseline(-0.3f, 0.0f);

    MatrixXd result = data;
    MNE_VERIFY(Numerics::rescale(interop::from_eigen(result), {times.data(), static_cast<std::size_t>(times.size())}, baseline, std::string("ratio")));

    // Constant data / mean(baseline) = 1.0 everywhere
    for (int i = 0; i < result.cols(); ++i) {
        MNE_VERIFY(std::abs(result(0, i) - 1.0) < m_dEpsilon);
    }
}

//=============================================================================================================

void TestMNEMath::testRescaleZscore()
{
    // Create data with known baseline stats
    MatrixXd data(1, 10);
    for (int i = 0; i < 10; ++i)
        data(0, i) = 1.0 + 0.1 * i;

    RowVectorXf times(10);
    for (int i = 0; i < 10; ++i)
        times(i) = -0.3f + 0.1f * i;

    std::pair<float, float> baseline(-0.3f, 0.0f);

    MatrixXd result = data;
    MNE_VERIFY(Numerics::rescale(interop::from_eigen(result), {times.data(), static_cast<std::size_t>(times.size())}, baseline, "zscore"));

    // Result should be z-scored; verify it's finite
    for (int i = 0; i < result.cols(); ++i) {
        MNE_VERIFY(std::isfinite(result(0, i)));
    }

    // mne.baseline.rescale(d, times, (None, 0), 'zscore') and (-0.1, 0.1) with 'logratio' / 'ratio'
    MatrixXd d(2, 5);
    d << 1, 2, 3, 4, 5, 2, 4, 4, 8, 10;
    RowVectorXf t(5);
    t << -0.2f, -0.1f, 0.0f, 0.1f, 0.2f;
    MatrixXd expected(2, 5);
    expected << -1.224744871391589, 0.0, 1.224744871391589, 2.449489742783178, 3.6742346141747673,
        -1.4142135623730951, 0.7071067811865474, 0.7071067811865474, 4.949747468305832, 7.071067811865475;
    result = d;
    MNE_VERIFY(Numerics::rescale(interop::from_eigen(result), {t.data(), 5}, std::pair<float, float>(-0.2f, 0.0f), "zscore"));
    MNE_VERIFY((result - expected).cwiseAbs().maxCoeff() < 1e-9);
    expected << -0.47712125471966244, -0.17609125905568127, 0.0, 0.12493873660829993, 0.2218487496163564,
        -0.42596873227228116, -0.12493873660829995, -0.12493873660829995, 0.17609125905568124, 0.27300127206373764;
    result = d;
    MNE_VERIFY(Numerics::rescale(interop::from_eigen(result), {t.data(), 5}, std::pair<float, float>(-0.1f, 0.1f), std::string("logratio")));
    MNE_VERIFY((result - expected).cwiseAbs().maxCoeff() < 1e-9);
    expected << 1.0 / 3, 2.0 / 3, 1.0, 4.0 / 3, 5.0 / 3, 0.375, 0.75, 0.75, 1.5, 1.875;
    result = d;
    MNE_VERIFY(Numerics::rescale(interop::from_eigen(result), {t.data(), 5}, std::pair<float, float>(-0.1f, 0.1f), "ratio"));
    MNE_VERIFY((result - expected).cwiseAbs().maxCoeff() < 1e-9);
}

//=============================================================================================================

void TestMNEMath::testRescalePercent()
{
    MatrixXd data(1, 10);
    data.setOnes();
    data *= 4.0;
    // Make some columns different to see percent change
    data(0, 5) = 8.0; // 100% increase from baseline mean of 4

    RowVectorXf times(10);
    for (int i = 0; i < 10; ++i)
        times(i) = -0.3f + 0.1f * i;

    std::pair<float, float> baseline(-0.3f, 0.0f);

    MatrixXd result = data;
    MNE_VERIFY(Numerics::rescale(interop::from_eigen(result), {times.data(), static_cast<std::size_t>(times.size())}, baseline, "percent"));

    // For column 5: (8-4)/4 = 1.0
    MNE_VERIFY(std::abs(result(0, 5) - 1.0) < m_dEpsilon);

    // For baseline columns: (4-4)/4 = 0.0
    MNE_VERIFY(std::abs(result(0, 0)) < m_dEpsilon);
}

//=============================================================================================================

void TestMNEMath::testRescaleInvalidMode()
{
    MatrixXd data(1, 5);
    data.setOnes();
    RowVectorXf times(5);
    for (int i = 0; i < 5; ++i)
        times(i) = (float)i;
    std::pair<float, float> baseline(0.0f, 2.0f);

    // Invalid mode should return input data unchanged
    MatrixXd result = data;
    MNE_VERIFY(!Numerics::rescale(interop::from_eigen(result), {times.data(), static_cast<std::size_t>(times.size())}, baseline, "invalid_mode"));
    MNE_VERIFY(!Numerics::rescale(interop::from_eigen(result), {times.data(), 2}, baseline, "mean"));
    MNE_VERIFY(!Numerics::rescale(interop::from_eigen(result), {times.data(), 5}, {20.0f, 30.0f}, "mean"));
    MNE_VERIFY(result.isApprox(data));
}

//=============================================================================================================

void TestMNEMath::testSortAscending()
{
    VectorXd v(5);
    v << 5.0, 3.0, 1.0, 4.0, 2.0;

    VectorXi idx = Linalg::sort<double>(v, false); // ascending

    // After sort, v should be: 1, 2, 3, 4, 5
    MNE_VERIFY(std::abs(v(0) - 1.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(v(1) - 2.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(v(2) - 3.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(v(3) - 4.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(v(4) - 5.0) < m_dEpsilon);

    // Original index of 1.0 was position 2
    MNE_COMPARE(idx(0), 2);
}

//=============================================================================================================

void TestMNEMath::testSortDescending()
{
    VectorXd v(5);
    v << 5.0, 3.0, 1.0, 4.0, 2.0;

    VectorXi idx = Linalg::sort<double>(v, true); // descending

    MNE_VERIFY(std::abs(v(0) - 5.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(v(1) - 4.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(v(2) - 3.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(v(3) - 2.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(v(4) - 1.0) < m_dEpsilon);

    // Original index of 5.0 was position 0
    MNE_COMPARE(idx(0), 0);
}

//=============================================================================================================

void TestMNEMath::testSortWithMatrix()
{
    VectorXd v(3);
    v << 3.0, 1.0, 2.0;

    MatrixXd mat(2, 3);
    mat << 10, 20, 30,
        40, 50, 60;

    VectorXi idx = Linalg::sort<double>(v, mat, false); // ascending

    // After sort: v = [1, 2, 3], mat columns reordered accordingly
    MNE_VERIFY(std::abs(v(0) - 1.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(v(1) - 2.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(v(2) - 3.0) < m_dEpsilon);

    // mat column for v=1.0 (originally col 1) should now be first
    MNE_VERIFY(std::abs(mat(0, 0) - 20.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(mat(1, 0) - 50.0) < m_dEpsilon);
}

//=============================================================================================================

void TestMNEMath::testSortrows()
{
    std::vector<Triplet<double>> triplets;
    triplets.push_back(Triplet<double>(3, 1, 10.0));
    triplets.push_back(Triplet<double>(1, 3, 20.0));
    triplets.push_back(Triplet<double>(2, 2, 30.0));

    auto sorted = Linalg::sortrows<double>(triplets, 0); // sort by row

    MNE_COMPARE((int)sorted.size(), 3);
    MNE_COMPARE(sorted[0].row(), 1);
    MNE_COMPARE(sorted[1].row(), 2);
    MNE_COMPARE(sorted[2].row(), 3);

    // Sort by column
    auto sorted2 = Linalg::sortrows<double>(triplets, 1);
    MNE_COMPARE(sorted2[0].col(), 1);
    MNE_COMPARE(sorted2[1].col(), 2);
    MNE_COMPARE(sorted2[2].col(), 3);
}

//=============================================================================================================

void TestMNEMath::testLog2()
{
    MNE_VERIFY(std::abs(Numerics::log2(1) - 0.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(Numerics::log2(2) - 1.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(Numerics::log2(4) - 2.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(Numerics::log2(8) - 3.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(Numerics::log2(1024) - 10.0) < m_dEpsilon);
    MNE_VERIFY(std::abs(Numerics::log2(0.5) - (-1.0)) < m_dEpsilon);
}

//=============================================================================================================

void TestMNEMath::testNchoose2EdgeCases()
{
    MNE_COMPARE(Numerics::nchoose2(0), 0);
    MNE_COMPARE(Numerics::nchoose2(1), 0);
    MNE_COMPARE(Numerics::nchoose2(3), 3);
}

//=============================================================================================================

void TestMNEMath::testHistcounts()
{
    // Create simple data matrix
    MatrixXd data(1, 10);
    data << 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0;

    mne::Vector<double> classLimits;
    mne::Vector<int> frequency;

    Numerics::histcounts<double>(interop::from_eigen(data), false, 5, classLimits, frequency);

    // Should have 5 classes + 1 limit
    MNE_COMPARE(classLimits.size(), std::size_t{6});
    MNE_COMPARE(frequency.size(), std::size_t{5});

    // Total frequency should equal number of data points
    int total = 0;
    for (std::size_t i = 0; i < frequency.size(); ++i)
        total += frequency[i];
    MNE_COMPARE(total, 10);

    // Test vector overload
    VectorXd colData(10);
    colData << 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0;
    mne::Vector<double> classLimits2;
    mne::Vector<int> frequency2;
    Numerics::histcounts<double>(VectorView<const double>(colData.data(), 10), false, 5, classLimits2, frequency2);
    MNE_COMPARE(frequency2.size(), std::size_t{5});

    // Test row vector overload
    RowVectorXd rowData(10);
    rowData << 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0;
    mne::Vector<double> classLimits3;
    mne::Vector<int> frequency3;
    Numerics::histcounts<double>(VectorView<const double>(rowData.data(), 10), false, 5, classLimits3, frequency3);
    MNE_COMPARE(frequency3.size(), std::size_t{5});

    // Test symmetric histogram
    MatrixXd symData(1, 6);
    symData << -5.0, -3.0, -1.0, 1.0, 3.0, 5.0;
    mne::Vector<double> symClassLimits;
    mne::Vector<int> symFrequency;
    Numerics::histcounts<double>(interop::from_eigen(symData), true, 4, symClassLimits, symFrequency);
    MNE_COMPARE(symClassLimits.size(), std::size_t{5});
    // Symmetric: limits should be mirrored
    MNE_VERIFY(std::abs(symClassLimits[0] + symClassLimits[4]) < m_dEpsilon);
    const int samples[] = {-2, -1, 0, 1, 2, 3};
    Numerics::histcounts<int>(VectorView<const int>(samples), false, 4, classLimits, frequency, -2, 2);
    MNE_VERIFY((frequency[0] == 1 && frequency[1] == 1 && frequency[2] == 0 && frequency[3] == 2));
}

//=============================================================================================================

void TestMNEMath::testPinv()
{
    // Test pinv of identity => identity
    MatrixXd I = MatrixXd::Identity(3, 3);
    const auto identity = Linalg::pinv(interop::from_eigen(I));
    MNE_VERIFY(interop::to_eigen(identity.view()).isApprox(I, 1e-10));

    const mne::Matrix<double> empty(0, 3);
    const auto emptyInverse = Linalg::pinv(empty.view());
    MNE_VERIFY(emptyInverse.extent(0) == 3 && emptyInverse.extent(1) == 0);

    // Rectangular matrix: A * pinv(A) * A ≈ A (Moore-Penrose condition)
    MatrixXd A(3, 2);
    A << 1, 2,
        3, 4,
        5, 6;
    const auto inverse = Linalg::pinv(interop::from_eigen(A));
    const auto A_pinv = interop::to_eigen(inverse.view());
    MNE_COMPARE(A_pinv.rows(), (Eigen::Index)2);
    MNE_COMPARE(A_pinv.cols(), (Eigen::Index)3);

    MatrixXd reconstructed = A * A_pinv * A;
    MNE_VERIFY(reconstructed.isApprox(A, 1e-10));
}

//=============================================================================================================

void TestMNEMath::testPinvRankDeficient()
{
    // Rank-1 matrix
    MatrixXd A(3, 3);
    A << 1, 2, 3,
        2, 4, 6,
        3, 6, 9;

    const auto inverse = Linalg::pinv(interop::from_eigen(A));
    const auto A_pinv = interop::to_eigen(inverse.view());
    // A = v v^T and v^T v = 14, so A+ = A / 196.
    MNE_VERIFY(A_pinv.isApprox(A / 196.0, 1e-12));

    // Moore-Penrose: A * A+ * A ≈ A
    MatrixXd reconstructed = A * A_pinv * A;
    MNE_VERIFY(reconstructed.isApprox(A, 1e-8));
}

//=============================================================================================================

namespace
{

MatrixXd randomMatrix(Index rows, Index cols, unsigned int seed)
{
    std::mt19937 generator(seed);
    std::uniform_real_distribution<double> uniform(-1.0, 1.0);
    MatrixXd matrix(rows, cols);
    for (Index j = 0; j < cols; ++j)
        for (Index i = 0; i < rows; ++i)
            matrix(i, j) = uniform(generator);
    return matrix;
}

} // namespace

//=============================================================================================================

void TestMNEMath::testThinSvd_data()
{
    mne::test::add_column<int>("rows");
    mne::test::add_column<int>("cols");
    mne::test::add_column<int>("rank");
    mne::test::new_row("small, direct") << 40 << 7 << 7;
    mne::test::new_row("tall, blocked") << 9000 << 120 << 120;
    mne::test::new_row("wide, blocked") << 120 << 9000 << 120;
    mne::test::new_row("wide, rank deficient") << 120 << 9000 << 100;
}

void TestMNEMath::testThinSvd()
{
    MNE_FETCH(int, rows);
    MNE_FETCH(int, cols);
    MNE_FETCH(int, rank);

    const int k = std::min(rows, cols);
    MatrixXd left = randomMatrix(rows, rank, 7);
    left.array().rowwise() *= RowVectorXd::LinSpaced(rank, 1.0, 1e3).array();
    const MatrixXd A = left * randomMatrix(rank, cols, 8);

    const Linalg::ThinSvd svd = Linalg::thin_svd(A);
    MNE_COMPARE(svd.singularValues.size(), static_cast<Index>(k));
    MNE_COMPARE(svd.U.rows(), static_cast<Index>(rows));
    MNE_COMPARE(svd.U.cols(), static_cast<Index>(k));
    MNE_COMPARE(svd.V.rows(), static_cast<Index>(cols));
    MNE_COMPARE(svd.V.cols(), static_cast<Index>(k));

    const BDCSVD<MatrixXd> reference(A);
    const double scale = reference.singularValues()(0);
    MNE_VERIFY((svd.singularValues - reference.singularValues()).cwiseAbs().maxCoeff() < 1e-12 * scale);
    for (Index i = 1; i < k; ++i)
        MNE_VERIFY(svd.singularValues(i) <= svd.singularValues(i - 1));

    MatrixXd reconstructed = svd.U;
    reconstructed.array().rowwise() *= svd.singularValues.transpose().array();
    reconstructed = reconstructed * svd.V.transpose();
    MNE_VERIFY((reconstructed - A).cwiseAbs().maxCoeff() < 1e-12 * scale);
    // Vectors of non-zero singular values are orthonormal
    const MatrixXd Ur = svd.U.leftCols(rank);
    const MatrixXd Vr = svd.V.leftCols(rank);
    MNE_VERIFY((Ur.transpose() * Ur - MatrixXd::Identity(rank, rank)).cwiseAbs().maxCoeff() < 1e-10);
    MNE_VERIFY((Vr.transpose() * Vr - MatrixXd::Identity(rank, rank)).cwiseAbs().maxCoeff() < 1e-10);
}

//=============================================================================================================

void TestMNEMath::testParallelProduct()
{
    const MatrixXd A = randomMatrix(300, 200, 11);
    const MatrixXd B = randomMatrix(200, 1001, 12);
    const MatrixXd expected = A * B;
    const MatrixXd product = Linalg::parallel_product(A, B);
    MNE_COMPARE(product.rows(), expected.rows());
    MNE_COMPARE(product.cols(), expected.cols());
    MNE_VERIFY((product - expected).cwiseAbs().maxCoeff() < 1e-12);

    const MatrixXd topA = A.topRows(3);
    const MatrixXd leftB = B.leftCols(2);
    const MatrixXd small = Linalg::parallel_product(topA, leftB);
    MNE_VERIFY((small - expected.topLeftCorner(3, 2)).cwiseAbs().maxCoeff() < 1e-12);
}

//=============================================================================================================

void TestMNEMath::testParallelGram()
{
    // Wide enough to be split into blocks, as a lead field of a few hundred channels
    const MatrixXd A = randomMatrix(120, 5003, 13);
    const MatrixXd expected = A * A.transpose();
    const MatrixXd gram = Linalg::parallel_gram(A);
    MNE_COMPARE(gram.rows(), expected.rows());
    MNE_COMPARE(gram.cols(), expected.cols());
    MNE_VERIFY((gram - expected).cwiseAbs().maxCoeff() < 1e-9);
    MNE_VERIFY(gram == gram.transpose());
    // The same result on every call (a fixed order of the blocks), and for a matrix too small to split
    MNE_VERIFY(Linalg::parallel_gram(A) == gram);
    const MatrixXd small = A.leftCols(4);
    MNE_VERIFY((Linalg::parallel_gram(small) - small * small.transpose()).cwiseAbs().maxCoeff() < 1e-12);
}

//=============================================================================================================

void TestMNEMath::cleanupTestCase()
{
    Log::info("TestMNEMath: All tests completed");
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestMNEMath, MNE_TEST(testGcd), MNE_TEST(testCombineXyz), MNE_TEST(testConditionNumber), MNE_TEST(testConditionSlope), MNE_TEST(testGetWhitener), MNE_TEST(testIntersect), MNE_TEST(testIsSparse), MNE_TEST(testMakeBlockDiag), MNE_TEST(testNchoose2), MNE_TEST(testRank), MNE_TEST(testRescaleMean), MNE_TEST(testRescaleRatio), MNE_TEST(testRescaleZscore), MNE_TEST(testRescalePercent), MNE_TEST(testRescaleInvalidMode), MNE_TEST(testSortAscending), MNE_TEST(testSortDescending), MNE_TEST(testSortWithMatrix), MNE_TEST(testSortrows), MNE_TEST(testLog2), MNE_TEST(testNchoose2EdgeCases), MNE_TEST(testHistcounts), MNE_TEST(testPinv), MNE_TEST(testPinvRankDeficient), MNE_TEST_DATA(testThinSvd), MNE_TEST(testParallelProduct), MNE_TEST(testParallelGram))
