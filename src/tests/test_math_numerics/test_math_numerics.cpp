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
#include <mne/math/matrix.h>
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
#include <array>
#include <cstddef>
#include <cstdint>
#include <random>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

static_assert(!MatrixXd::IsRowMajor);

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
    const double vec[]{1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
    const auto result = Linalg::combine_xyz(vec);
    MNE_COMPARE(result.size(), std::size_t{2});

    // First entry: 1^2 + 2^2 + 3^2 = 14
    MNE_VERIFY(std::abs(result[0] - 14.0) < m_dEpsilon);
    // Second entry: 4^2 + 5^2 + 6^2 = 77
    MNE_VERIFY(std::abs(result[1] - 77.0) < m_dEpsilon);

    // Edge case: input size not multiple of 3 should return empty vector
    MNE_VERIFY(Linalg::combine_xyz(VectorView<const double>(vec).first(5)).size() == 0);
}

//=============================================================================================================

void TestMNEMath::testConditionNumber()
{
    // Well-conditioned identity matrix => condition number = 1
    mne::Matrix<double> I(3, 3);
    I[0, 0] = I[1, 1] = I[2, 2] = 1;
    mne::Vector<double> s;
    double c = Linalg::getConditionNumber(I.view(), s);
    MNE_VERIFY(std::abs(c - 1.0) < m_dEpsilon);
    MNE_COMPARE(s.size(), std::size_t{3});

    // Ill-conditioned matrix
    mne::Matrix<double> A(2, 2);
    A[0, 0] = 1.0;
    A[1, 1] = 1e-10;
    double c2 = Linalg::getConditionNumber(A.view(), s);
    MNE_VERIFY(c2 > 1e9);
}

//=============================================================================================================

void TestMNEMath::testConditionSlope()
{
    mne::Matrix<double> I(3, 3);
    I[0, 0] = I[1, 1] = I[2, 2] = 1;
    mne::Vector<double> s;
    double c = Linalg::getConditionSlope(I.view(), s);
    // For identity: max/mean = 1/1 = 1
    MNE_VERIFY(std::abs(c - 1.0) < m_dEpsilon);
}

//=============================================================================================================

void TestMNEMath::testGetWhitener()
{
    // Create a simple 3x3 symmetric positive definite matrix (covariance)
    const double cov[]{4.0, 2.0, 0.0, 2.0, 3.0, 1.0, 0.0, 1.0, 2.0};

    mne::Vector<double> eig;
    mne::Matrix<double> eigvec;

    // Full rank: PCA retains all three eigenvectors.
    for (const bool pca : {false, true}) {
        Linalg::get_whitener(MatrixView<const double>(cov, 3, 3), pca, "test", eig, eigvec);
        MNE_COMPARE(eig.size(), std::size_t{3});
        MNE_COMPARE(eigvec.extent(0), std::size_t{3});
        MNE_COMPARE(eigvec.extent(1), std::size_t{3});
    }

    // Rank 2: PCA keeps the two eigenvectors of the non-zero eigenvalues (3 and 1), one per row
    MatrixXd rank2 = MatrixXd::Zero(3, 3);
    rank2.topLeftCorner(2, 2) << 2.0, 1.0, 1.0, 2.0;
    Linalg::get_whitener(MatrixView<const double>(rank2.data(), rank2.rows(), rank2.cols()), true, std::string("test"), eig, eigvec);
    MNE_COMPARE(eig.size(), std::size_t{3});
    MNE_COMPARE(eigvec.extent(0), std::size_t{2});
    MNE_COMPARE(eigvec.extent(1), std::size_t{3});
    MNE_COMPARE(eig[0], 0.0);
    const Map<const MatrixXd> rows(eigvec.data_handle(), eigvec.extent(0), eigvec.extent(1));
    MNE_VERIFY((rows * rank2 * rows.transpose() - Vector2d(1.0, 3.0).asDiagonal().toDenseMatrix()).cwiseAbs().maxCoeff() < 1e-12);
}

//=============================================================================================================

void TestMNEMath::testIntersect()
{
    const int v1[]{1, 3, 5, 7, 9};
    const int v2[]{9, 5, 8, 3};
    mne::Vector<int> idx_sel;
    const auto result = Linalg::intersect(v1, v2, idx_sel);

    MNE_VERIFY(std::ranges::equal(result.view(), std::array{3, 5, 9}));
    MNE_VERIFY(std::ranges::equal(idx_sel.view(), std::array{1, 2, 4}));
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
    // Each pair of columns becomes a diagonal block. Check every value and all implicit zeros via CSC.
    const double values[]{1, 5, 2, 6, 3, 7, 4, 8};
    const auto blocks = Linalg::make_block_diag(MatrixView<const double>(values, 2, 4), 2);
    MNE_COMPARE(blocks.extent(0), std::size_t{4});
    MNE_COMPARE(blocks.extent(1), std::size_t{4});
    MNE_VERIFY(std::ranges::equal(blocks.outer_starts(), std::array{0, 2, 4, 6, 8}));
    MNE_VERIFY(std::ranges::equal(blocks.inner_indices(), std::array{0, 1, 0, 1, 2, 3, 2, 3}));
    MNE_VERIFY(std::ranges::equal(blocks.values(), values));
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
    mne::Matrix<double> A(3, 3);
    A[0, 0] = 1;
    A[1, 1] = 2;
    A[2, 2] = 3;
    MNE_COMPARE(Linalg::rank(A.view()), std::int32_t{3});

    // Rank deficient: last row is sum of first two
    mne::Matrix<double> B(3, 3);
    B[0, 0] = B[1, 1] = B[2, 0] = B[2, 1] = 1;
    MNE_COMPARE(Linalg::rank(B.view()), std::int32_t{2});

    // Zero matrix
    const mne::Matrix<double> Z(3, 3);
    MNE_COMPARE(Linalg::rank(Z.view()), std::int32_t{0});

    // Identity
    mne::Matrix<double> I(5, 5);
    for (std::size_t i = 0; i < 5; ++i) {
        I[i, i] = 1;
    }
    MNE_COMPARE(Linalg::rank(I.view()), std::int32_t{5});
}

//=============================================================================================================

void TestMNEMath::testRescaleMean()
{
    // Simple 2x10 data, baseline in first 3 columns
    mne::Matrix<double> result(2, 10);
    for (std::size_t i = 0; i < 10; ++i) {
        result[0, i] = 2.0;
        result[1, i] = 4.0;
    }

    std::array<float, 10> times{};
    for (int i = 0; i < 10; ++i)
        times[i] = -0.3f + 0.1f * i; // -0.3 to 0.6

    std::pair<float, float> baseline(-0.3f, 0.0f);

    MNE_VERIFY(Numerics::rescale(result.view(), times, baseline, "mean"));

    // Mean baseline subtraction: data - mean(baseline) should give zeros for constant data
    for (std::size_t i = 0; i < result.extent(1); ++i) {
        MNE_VERIFY(std::abs(result[0, i]) < m_dEpsilon);
        MNE_VERIFY(std::abs(result[1, i]) < m_dEpsilon);
    }
}

//=============================================================================================================

void TestMNEMath::testRescaleRatio()
{
    mne::Matrix<double> result(1, 10);
    std::fill_n(result.data_handle(), result.size(), 2.0);

    std::array<float, 10> times{};
    for (int i = 0; i < 10; ++i)
        times[i] = -0.3f + 0.1f * i;

    std::pair<float, float> baseline(-0.3f, 0.0f);

    MNE_VERIFY(Numerics::rescale(result.view(), times, baseline, std::string("ratio")));

    // Constant data / mean(baseline) = 1.0 everywhere
    for (std::size_t i = 0; i < result.extent(1); ++i) {
        MNE_VERIFY(std::abs(result[0, i] - 1.0) < m_dEpsilon);
    }
}

//=============================================================================================================

void TestMNEMath::testRescaleZscore()
{
    // Create data with known baseline stats
    mne::Matrix<double> result(1, 10);
    for (int i = 0; i < 10; ++i)
        result[0, i] = 1.0 + 0.1 * i;

    std::array<float, 10> times{};
    for (int i = 0; i < 10; ++i)
        times[i] = -0.3f + 0.1f * i;

    std::pair<float, float> baseline(-0.3f, 0.0f);

    MNE_VERIFY(Numerics::rescale(result.view(), times, baseline, "zscore"));

    // Result should be z-scored; verify it's finite
    for (std::size_t i = 0; i < result.extent(1); ++i) {
        MNE_VERIFY(std::isfinite(result[0, i]));
    }

    // mne.baseline.rescale(d, times, (None, 0), 'zscore') and (-0.1, 0.1) with 'logratio' / 'ratio'
    const std::array d{1.0, 2.0, 2.0, 4.0, 3.0, 4.0, 4.0, 8.0, 5.0, 10.0};
    auto samples = d;
    const MatrixView<double> values(samples.data(), 2, 5);
    const Map<const MatrixXd> actual(samples.data(), 2, 5);
    const std::array t{-0.2f, -0.1f, 0.0f, 0.1f, 0.2f};
    MatrixXd expected(2, 5);
    expected << -1.224744871391589, 0.0, 1.224744871391589, 2.449489742783178, 3.6742346141747673,
        -1.4142135623730951, 0.7071067811865474, 0.7071067811865474, 4.949747468305832, 7.071067811865475;
    MNE_VERIFY(Numerics::rescale(values, t, std::pair<float, float>(-0.2f, 0.0f), "zscore"));
    MNE_VERIFY((actual - expected).cwiseAbs().maxCoeff() < 1e-9);
    expected << -0.47712125471966244, -0.17609125905568127, 0.0, 0.12493873660829993, 0.2218487496163564,
        -0.42596873227228116, -0.12493873660829995, -0.12493873660829995, 0.17609125905568124, 0.27300127206373764;
    samples = d;
    MNE_VERIFY(Numerics::rescale(values, t, std::pair<float, float>(-0.1f, 0.1f), std::string("logratio")));
    MNE_VERIFY((actual - expected).cwiseAbs().maxCoeff() < 1e-9);
    expected << 1.0 / 3, 2.0 / 3, 1.0, 4.0 / 3, 5.0 / 3, 0.375, 0.75, 0.75, 1.5, 1.875;
    samples = d;
    MNE_VERIFY(Numerics::rescale(values, t, std::pair<float, float>(-0.1f, 0.1f), "ratio"));
    MNE_VERIFY((actual - expected).cwiseAbs().maxCoeff() < 1e-9);
}

//=============================================================================================================

void TestMNEMath::testRescalePercent()
{
    mne::Matrix<double> result(1, 10);
    std::fill_n(result.data_handle(), result.size(), 4.0);
    // Make some columns different to see percent change
    result[0, 5] = 8.0; // 100% increase from baseline mean of 4

    std::array<float, 10> times{};
    for (int i = 0; i < 10; ++i)
        times[i] = -0.3f + 0.1f * i;

    std::pair<float, float> baseline(-0.3f, 0.0f);

    MNE_VERIFY(Numerics::rescale(result.view(), times, baseline, "percent"));

    // For column 5: (8-4)/4 = 1.0
    MNE_VERIFY(std::abs(result[0, 5] - 1.0) < m_dEpsilon);

    // For baseline columns: (4-4)/4 = 0.0
    MNE_VERIFY(std::abs(result[0, 0]) < m_dEpsilon);
}

//=============================================================================================================

void TestMNEMath::testRescaleInvalidMode()
{
    mne::Matrix<double> result(1, 5);
    std::fill_n(result.data_handle(), result.size(), 1.0);
    std::array<float, 5> times{};
    for (int i = 0; i < 5; ++i)
        times[i] = (float)i;
    std::pair<float, float> baseline(0.0f, 2.0f);

    // Invalid mode should return input data unchanged
    MNE_VERIFY(!Numerics::rescale(result.view(), times, baseline, "invalid_mode"));
    MNE_VERIFY(!Numerics::rescale(result.view(), {times.data(), 2}, baseline, "mean"));
    MNE_VERIFY(!Numerics::rescale(result.view(), {times.data(), 5}, {20.0f, 30.0f}, "mean"));
    for (std::size_t i = 0; i < result.extent(1); ++i) {
        MNE_VERIFY((result[0, i] == 1.0));
    }
}

//=============================================================================================================

void TestMNEMath::testSortAscending()
{
    double v[]{5.0, 3.0, 1.0, 4.0, 2.0};
    const auto idx = Linalg::sort<double>(v, false);
    MNE_VERIFY(std::ranges::equal(v, std::array{1.0, 2.0, 3.0, 4.0, 5.0}));
    MNE_VERIFY(std::ranges::equal(idx.view(), std::array{2, 4, 1, 3, 0}));
}

//=============================================================================================================

void TestMNEMath::testSortDescending()
{
    double v[]{5.0, 3.0, 1.0, 4.0, 2.0};
    const auto idx = Linalg::sort<double>(v, true);
    MNE_VERIFY(std::ranges::equal(v, std::array{5.0, 4.0, 3.0, 2.0, 1.0}));
    MNE_VERIFY(std::ranges::equal(idx.view(), std::array{0, 3, 1, 4, 2}));
}

//=============================================================================================================

void TestMNEMath::testSortWithMatrix()
{
    double keys[]{3.0, 1.0, 2.0};
    double columns[]{10, 40, 20, 50, 30, 60};
    const auto idx = Linalg::sort<double>(keys, MatrixView<double>(columns, 2, 3), false);
    MNE_VERIFY(std::ranges::equal(keys, std::array{1.0, 2.0, 3.0}));
    MNE_VERIFY(std::ranges::equal(idx.view(), std::array{1, 2, 0}));
    MNE_VERIFY(std::ranges::equal(columns, std::array{20.0, 50.0, 30.0, 60.0, 10.0, 40.0}));
}

//=============================================================================================================

void TestMNEMath::testSortrows()
{
    std::vector<Triplet<double>> triplets;
    triplets.push_back(Triplet<double>(3, 1, 10.0));
    triplets.push_back(Triplet<double>(1, 3, 20.0));
    triplets.push_back(Triplet<double>(2, 2, 30.0));

    const auto sorted = Linalg::sortrows(triplets, 0); // sort by row

    MNE_COMPARE((int)sorted.size(), 3);
    MNE_COMPARE(sorted[0].row(), 1);
    MNE_COMPARE(sorted[1].row(), 2);
    MNE_COMPARE(sorted[2].row(), 3);

    // Sort by column
    const auto sorted2 = Linalg::sortrows(triplets, 1);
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
    const double data[]{1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0};

    mne::Vector<double> classLimits;
    mne::Vector<int> frequency;

    Numerics::histcounts<double>(MatrixView<const double>(data, 1, 10), false, 5, classLimits, frequency);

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
    const double symData[]{-5.0, -3.0, -1.0, 1.0, 3.0, 5.0};
    mne::Vector<double> symClassLimits;
    mne::Vector<int> symFrequency;
    Numerics::histcounts<double>(MatrixView<const double>(symData, 1, 6), true, 4, symClassLimits, symFrequency);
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
    const auto identity = Linalg::pinv(MatrixView<const double>(I.data(), I.rows(), I.cols()));
    MNE_VERIFY(Map<const MatrixXd>(identity.data_handle(), identity.extent(0), identity.extent(1)).isApprox(I, 1e-10));

    const mne::Matrix<double> empty(0, 3);
    const auto emptyInverse = Linalg::pinv(empty.view());
    MNE_VERIFY(emptyInverse.extent(0) == 3 && emptyInverse.extent(1) == 0);

    // Rectangular matrix: A * pinv(A) * A ≈ A (Moore-Penrose condition)
    MatrixXd A(3, 2);
    A << 1, 2,
        3, 4,
        5, 6;
    const auto inverse = Linalg::pinv(MatrixView<const double>(A.data(), A.rows(), A.cols()));
    const Map<const MatrixXd> A_pinv(inverse.data_handle(), inverse.extent(0), inverse.extent(1));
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

    const auto inverse = Linalg::pinv(MatrixView<const double>(A.data(), A.rows(), A.cols()));
    const Map<const MatrixXd> A_pinv(inverse.data_handle(), inverse.extent(0), inverse.extent(1));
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

    const Linalg::ThinSvd svd = Linalg::thin_svd(MatrixView<const double>(A.data(), A.rows(), A.cols()));
    MNE_COMPARE(svd.singularValues.size(), static_cast<std::size_t>(k));
    const Map<const VectorXd> singularValues(svd.singularValues.data_handle(), k);
    const Map<const MatrixXd> U(svd.U.data_handle(), svd.U.extent(0), svd.U.extent(1));
    const Map<const MatrixXd> V(svd.V.data_handle(), svd.V.extent(0), svd.V.extent(1));
    MNE_COMPARE(U.rows(), static_cast<Index>(rows));
    MNE_COMPARE(U.cols(), static_cast<Index>(k));
    MNE_COMPARE(V.rows(), static_cast<Index>(cols));
    MNE_COMPARE(V.cols(), static_cast<Index>(k));

    const BDCSVD<MatrixXd> reference(A);
    const double scale = reference.singularValues()(0);
    MNE_VERIFY((singularValues - reference.singularValues()).cwiseAbs().maxCoeff() < 1e-12 * scale);
    for (Index i = 1; i < k; ++i)
        MNE_VERIFY(singularValues(i) <= singularValues(i - 1));

    MatrixXd reconstructed = U;
    reconstructed.array().rowwise() *= singularValues.transpose().array();
    reconstructed = reconstructed * V.transpose();
    MNE_VERIFY((reconstructed - A).cwiseAbs().maxCoeff() < 1e-12 * scale);
    // Vectors of non-zero singular values are orthonormal
    const MatrixXd Ur = U.leftCols(rank);
    const MatrixXd Vr = V.leftCols(rank);
    MNE_VERIFY((Ur.transpose() * Ur - MatrixXd::Identity(rank, rank)).cwiseAbs().maxCoeff() < 1e-10);
    MNE_VERIFY((Vr.transpose() * Vr - MatrixXd::Identity(rank, rank)).cwiseAbs().maxCoeff() < 1e-10);
}

//=============================================================================================================

void TestMNEMath::testParallelProduct()
{
    const MatrixXd A = randomMatrix(300, 200, 11);
    const MatrixXd B = randomMatrix(200, 1001, 12);
    const MatrixXd expected = A * B;
    const auto result = Linalg::parallel_product(MatrixView<const double>(A.data(), A.rows(), A.cols()), MatrixView<const double>(B.data(), B.rows(), B.cols()));
    const Map<const MatrixXd> product(result.data_handle(), result.extent(0), result.extent(1));
    MNE_COMPARE(product.rows(), expected.rows());
    MNE_COMPARE(product.cols(), expected.cols());
    MNE_VERIFY((product - expected).cwiseAbs().maxCoeff() < 1e-12);

    const MatrixXd topA = A.topRows(3);
    const MatrixXd leftB = B.leftCols(2);
    const auto small = Linalg::parallel_product(MatrixView<const double>(topA.data(), topA.rows(), topA.cols()), MatrixView<const double>(leftB.data(), leftB.rows(), leftB.cols()));
    MNE_VERIFY((Map<const MatrixXd>(small.data_handle(), small.extent(0), small.extent(1)) - expected.topLeftCorner(3, 2)).cwiseAbs().maxCoeff() < 1e-12);
}

//=============================================================================================================

void TestMNEMath::testParallelGram()
{
    // Wide enough to be split into blocks, as a lead field of a few hundred channels
    const MatrixXd A = randomMatrix(120, 5003, 13);
    const MatrixXd expected = A * A.transpose();
    const auto result = Linalg::parallel_gram(MatrixView<const double>(A.data(), A.rows(), A.cols()));
    const Map<const MatrixXd> gram(result.data_handle(), result.extent(0), result.extent(1));
    MNE_COMPARE(gram.rows(), expected.rows());
    MNE_COMPARE(gram.cols(), expected.cols());
    MNE_VERIFY((gram - expected).cwiseAbs().maxCoeff() < 1e-9);
    MNE_VERIFY(gram == gram.transpose());
    // The same result on every call (a fixed order of the blocks), and for a matrix too small to split
    const auto repeated = Linalg::parallel_gram(MatrixView<const double>(A.data(), A.rows(), A.cols()));
    MNE_VERIFY(Map<const MatrixXd>(repeated.data_handle(), repeated.extent(0), repeated.extent(1)) == gram);
    const MatrixXd small = A.leftCols(4);
    const auto smallGram = Linalg::parallel_gram(MatrixView<const double>(small.data(), small.rows(), small.cols()));
    MNE_VERIFY((Map<const MatrixXd>(smallGram.data_handle(), smallGram.extent(0), smallGram.extent(1)) - small * small.transpose()).cwiseAbs().maxCoeff() < 1e-12);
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
