//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_stats_cluster_permutation_test.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April, 2026
 * @brief    Tests for STS library (cluster permutation, t-test, f-test, multiple comparisons).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/stats/adjacency.h>
#include <mne/stats/cluster_permutation_test.h>
#include <mne/stats/t_test.h>
#include <mne/stats/f_test.h>
#include <mne/stats/multiple_comparison_correction.h>
#include <mne/base/string_utils.h>
#include <mne/core/channel_info.h>
#include <mne/core/info.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Sparse>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <initializer_list>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>
#include <string>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * DECLARE CLASS TestStatsClusterPermutationTest
 *
 * @brief The TestStatsClusterPermutationTest class provides tests for the STS statistics library.
 */
class TestStatsClusterPermutationTest
{
public:
    void initTestCase();

    // T-test
    void testTtestOneSample();
    void testTtestOneSampleZeroMean();
    void testTtestPaired();
    void testTtestIndependent();
    void testTtestDegreesOfFreedom();

    // F-test
    void testFtestOneWay();
    void testFtestEqualGroups();
    void testFtestDegreesOfFreedom();

    // Multiple comparison correction
    void testBonferroni();
    void testHolmBonferroni();
    void testFdr();
    void testCorrectionBounds();

    // Cluster permutation test
    void testClusterPermutationBasic();
    void testClusterPermutationNullDistribution();
    void testClusterPermutationStrongEffect();
    void testClusterPvalueFloorOneSampleAndFtest();
    void testClusterPvaluesIncludeTiedMaxima();

    // Reference values were produced with scipy 1.16 / mne 1.11 (scipy.stats.ttest_*, f_oneway,
    // spatio_temporal_tris_adjacency, permutation_cluster_*_test) or MNE-Python 1.13.2 (corrections).
    void testTtestsMatchScipy();
    void testPermutationTtestMatchesMne();
    void testFtestMatchesScipy();
    void testCorrectionsMatchMne();
    void testTrisAdjacencyMatchesMne();
    void testCombineAdjacencyMatchesMne();
    void testClusterThresholdMatchesMne();
    void testTfceMatchesMne();
    void testClusterSumsMatchMne();

    void cleanupTestCase();

private:
    Eigen::SparseMatrix<int> createChainAdjacency(int n) const;
    static Eigen::MatrixXd oracleObservations(int nObs, int offset, double shiftFirstThree, double shiftRest);
    static Eigen::MatrixXd oracleSubject(int s, int group);
    static void compareValues(const Eigen::MatrixXd& got, const std::vector<double>& expected, double tol);
    static void compareCorrections(std::span<const double> actual, std::initializer_list<double> expected);
    static mne::StringList upperEdges(const Eigen::SparseMatrix<int>& adjacency);
};

//=============================================================================================================

void TestStatsClusterPermutationTest::initTestCase()
{
}

//=============================================================================================================

Eigen::SparseMatrix<int> TestStatsClusterPermutationTest::createChainAdjacency(int n) const
{
    // Simple chain adjacency: each vertex connected to its neighbors
    SparseMatrix<int> adj(n, n);
    std::vector<Triplet<int>> triplets;
    for (int i = 0; i < n - 1; ++i) {
        triplets.push_back(Triplet<int>(i, i + 1, 1));
        triplets.push_back(Triplet<int>(i + 1, i, 1));
    }
    adj.setFromTriplets(triplets.begin(), triplets.end());
    return adj;
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testTtestOneSample()
{
    // 20 observations, 5 spatial points — test against mu=0
    MatrixXd data = MatrixXd::Random(20, 5) + MatrixXd::Constant(20, 5, 2.0);

    TTest result = TTest::oneSample(data, 0.0);

    MNE_COMPARE(static_cast<int>(result.matTstat.rows()), 1);
    MNE_COMPARE(static_cast<int>(result.matTstat.cols()), 5);
    MNE_COMPARE(static_cast<int>(result.matPval.cols()), 5);

    // With mean shifted by 2, t should be positive and significant
    for (int i = 0; i < 5; ++i) {
        MNE_VERIFY(result.matTstat(0, i) > 0);
        MNE_VERIFY(result.matPval(0, i) < 0.05);
    }
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testTtestOneSampleZeroMean()
{
    // Large sample of zero-mean noise — should not reject H0
    MatrixXd data = MatrixXd::Random(100, 3);

    TTest result = TTest::oneSample(data, 0.0);

    // With zero-mean noise and large N, p-values should generally be > 0.01
    // (not always, so just check t-stats are small relative to offset tests)
    for (int i = 0; i < 3; ++i) {
        MNE_VERIFY(std::abs(result.matTstat(0, i)) < 5.0);
    }
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testTtestPaired()
{
    MatrixXd dataA = MatrixXd::Random(15, 4);
    MatrixXd dataB = dataA + MatrixXd::Constant(15, 4, 3.0); // B = A + 3

    TTest result = TTest::paired(dataA, dataB);

    MNE_COMPARE(static_cast<int>(result.matTstat.cols()), 4);

    // Difference is constant 3.0, so t should be large and negative (A < B)
    for (int i = 0; i < 4; ++i) {
        MNE_VERIFY(result.matTstat(0, i) < 0);
        MNE_VERIFY(result.matPval(0, i) < 0.001);
    }
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testTtestIndependent()
{
    MatrixXd dataA = MatrixXd::Random(20, 3);
    MatrixXd dataB = MatrixXd::Random(25, 3) + MatrixXd::Constant(25, 3, 5.0);

    TTest result = TTest::independent(dataA, dataB);

    MNE_COMPARE(static_cast<int>(result.matTstat.cols()), 3);

    // Groups differ by 5.0, should be significant
    for (int i = 0; i < 3; ++i) {
        MNE_VERIFY(result.matPval(0, i) < 0.05);
    }
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testTtestDegreesOfFreedom()
{
    MatrixXd data = MatrixXd::Random(30, 2);
    TTest result = TTest::oneSample(data, 0.0);
    MNE_COMPARE(result.degreesOfFreedom, 29); // N - 1
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testFtestOneWay()
{
    // Three groups with distinct means
    std::vector<MatrixXd> groups;
    groups.push_back(MatrixXd::Random(20, 3));
    groups.push_back(MatrixXd::Random(20, 3) + MatrixXd::Constant(20, 3, 3.0));
    groups.push_back(MatrixXd::Random(20, 3) + MatrixXd::Constant(20, 3, 6.0));

    FTest result = FTest::oneWay(groups);

    MNE_COMPARE(static_cast<int>(result.matFstat.cols()), 3);
    MNE_COMPARE(static_cast<int>(result.matPval.cols()), 3);

    // F-stat should be large and p-values small
    for (int i = 0; i < 3; ++i) {
        MNE_VERIFY(result.matFstat(0, i) > 1.0);
        MNE_VERIFY(result.matPval(0, i) < 0.05);
    }
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testFtestEqualGroups()
{
    // Three groups from same distribution — should not reject H0
    std::vector<MatrixXd> groups;
    groups.push_back(MatrixXd::Random(30, 2));
    groups.push_back(MatrixXd::Random(30, 2));
    groups.push_back(MatrixXd::Random(30, 2));

    FTest result = FTest::oneWay(groups);

    // F-stat should be small (groups come from same distribution)
    for (int i = 0; i < 2; ++i) {
        MNE_VERIFY(result.matFstat(0, i) < 20.0); // Generous bound
    }
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testFtestDegreesOfFreedom()
{
    std::vector<MatrixXd> groups;
    groups.push_back(MatrixXd::Random(10, 2));
    groups.push_back(MatrixXd::Random(10, 2));
    groups.push_back(MatrixXd::Random(10, 2));

    FTest result = FTest::oneWay(groups);

    MNE_COMPARE(result.dfBetween, 2); // k - 1
    MNE_COMPARE(result.dfWithin, 27); // N - k
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testBonferroni()
{
    constexpr double pValues[] = {0.01, 0.04, 0.005, 0.10, 0.03};
    MultipleComparisonCorrection::RejectMask reject;
    const auto corrected = MultipleComparisonCorrection::bonferroni(pValues, 0.05, &reject);
    compareCorrections(corrected, {0.05, 0.20, 0.025, 0.50, 0.15});
    MNE_COMPARE(reject, (MultipleComparisonCorrection::RejectMask{0, 0, 1, 0, 0}));
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testHolmBonferroni()
{
    // Sorted products 4*0.02, 3*0.02, 2*0.1, 1*0.9: both ties take the first maximum.
    constexpr double pValues[] = {0.1, 0.02, 0.02, 0.9};
    compareCorrections(MultipleComparisonCorrection::holmBonferroni(pValues), {0.2, 0.08, 0.08, 0.9});
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testFdr()
{
    using Method = MultipleComparisonCorrection::FdrMethod;
    MultipleComparisonCorrection::RejectMask reject;
    // Rank one fails its own bound but passes with rank two. Equality at rank two rejects neither.
    constexpr double tied[] = {0.03125, 0.03125, 0.9, 0.25};
    compareCorrections(MultipleComparisonCorrection::fdr(tied, 0.0625, Method::Independent, &reject),
                       {0.0625, 0.0625, 0.9, 1.0 / 3.0});
    MNE_COMPARE(reject, (MultipleComparisonCorrection::RejectMask{0, 0, 0, 0}));
    MultipleComparisonCorrection::fdr(tied, std::nextafter(0.0625, 1.0), Method::Independent, &reject);
    MNE_COMPARE(reject, (MultipleComparisonCorrection::RejectMask{1, 1, 0, 0}));

    // BY: H_2 = 3/2, so rank one's threshold is alpha / 3.
    constexpr double dependent[] = {0.125, 0.75};
    compareCorrections(MultipleComparisonCorrection::fdr(dependent, 0.375, Method::NegativelyCorrelated, &reject), {0.375, 1.0});
    MNE_COMPARE(reject, (MultipleComparisonCorrection::RejectMask{0, 0}));
    MultipleComparisonCorrection::fdr(dependent, 0.4, Method::NegativelyCorrelated, &reject);
    MNE_COMPARE(reject, (MultipleComparisonCorrection::RejectMask{1, 0}));
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testCorrectionBounds()
{
    MultipleComparisonCorrection::RejectMask reject{1};
    MNE_VERIFY(MultipleComparisonCorrection::bonferroni({}, 0.05, &reject).empty());
    MNE_VERIFY(reject.empty());
    MNE_VERIFY(MultipleComparisonCorrection::holmBonferroni({}).empty());
    constexpr double endpoints[] = {1.0, 0.0};
    compareCorrections(MultipleComparisonCorrection::fdr(endpoints, 1.0, MultipleComparisonCorrection::FdrMethod::Independent, &reject), {1.0, 0.0});
    MNE_COMPARE(reject, (MultipleComparisonCorrection::RejectMask{0, 1}));
    MNE_VERIFY(MultipleComparisonCorrection::fdr({}, 0.05, MultipleComparisonCorrection::FdrMethod::NegativelyCorrelated, &reject).empty());
    MNE_VERIFY(reject.empty());

    constexpr double invalid[] = {0.1, std::numeric_limits<double>::quiet_NaN(), 0.2};
    MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, (void)MultipleComparisonCorrection::holmBonferroni(invalid));
    MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, MultipleComparisonCorrection::fdr(invalid));
    MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, MultipleComparisonCorrection::bonferroni(endpoints, -0.1));
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testClusterPermutationBasic()
{
    // Two groups of 10 observations across 8 spatial points.
    // ClusterPermutationTest::permutationTest expects each observation as a
    // (nChannels x nTimes) matrix where nChannels matches the
    // adjacency dimension. We use nTimes=1 here.
    int nObs = 10;
    int nSpace = 8;

    std::vector<MatrixXd> dataA, dataB;
    for (int i = 0; i < nObs; ++i) {
        dataA.push_back(MatrixXd::Random(nSpace, 1));
        dataB.push_back(MatrixXd::Random(nSpace, 1) + MatrixXd::Constant(nSpace, 1, 3.0));
    }

    SparseMatrix<int> adj = createChainAdjacency(nSpace);

    ClusterPermutationTest result = ClusterPermutationTest::permutationTest(
        dataA, dataB, adj, 100, 0.05, 0.05);

    // Result should have the right dimensions
    MNE_COMPARE(static_cast<int>(result.matTObs.rows()), nSpace);
    // Cluster threshold should be set
    MNE_VERIFY(result.clusterThreshold > 0);
    // The shift of 3 is never exceeded by a permutation; p is still >= 1/(100+1) as in mne-python
    MNE_VERIFY(!result.vecClusterPvals.empty());
    for (double p : result.vecClusterPvals) {
        MNE_VERIFY2(p >= 1.0 / 101.0 && p <= 1.0, std::format("{}", p));
    }
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testClusterPermutationNullDistribution()
{
    // Same distribution in both groups — should not find significant clusters
    int nObs = 15;
    int nSpace = 6;

    std::vector<MatrixXd> dataA, dataB;
    for (int i = 0; i < nObs; ++i) {
        dataA.push_back(MatrixXd::Random(nSpace, 1));
        dataB.push_back(MatrixXd::Random(nSpace, 1));
    }

    SparseMatrix<int> adj = createChainAdjacency(nSpace);

    ClusterPermutationTest result = ClusterPermutationTest::permutationTest(
        dataA, dataB, adj, 50, 0.05, 0.05);

    // Under null, most cluster p-values should be > 0.05
    int nSignificant = 0;
    for (double p : result.vecClusterPvals) {
        if (p < 0.05)
            ++nSignificant;
    }
    // At most 1 significant cluster by chance (generous)
    MNE_VERIFY(nSignificant <= 2);
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testClusterPermutationStrongEffect()
{
    // Strong signal at spatial points 2-5 — should detect a cluster there
    int nObs = 20;
    int nSpace = 8;

    std::vector<MatrixXd> dataA, dataB;
    for (int i = 0; i < nObs; ++i) {
        MatrixXd a = MatrixXd::Random(nSpace, 1) * 0.1;
        MatrixXd b = MatrixXd::Random(nSpace, 1) * 0.1;
        // Add strong effect at spatial positions 2-5
        for (int j = 2; j <= 5; ++j) {
            b(j, 0) += 10.0;
        }
        dataA.push_back(a);
        dataB.push_back(b);
    }

    SparseMatrix<int> adj = createChainAdjacency(nSpace);

    ClusterPermutationTest result = ClusterPermutationTest::permutationTest(
        dataA, dataB, adj, 200, 0.05, 0.05);

    // Should detect at least one significant cluster
    bool foundSignificant = false;
    for (double p : result.vecClusterPvals) {
        if (p < 0.05) {
            foundSignificant = true;
            break;
        }
    }
    MNE_VERIFY(foundSignificant);
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testClusterPvalueFloorOneSampleAndFtest()
{
    // An effect no permutation reaches: p must be exactly 1/(nPerm+1), as in mne-python
    const int nSpace = 6;
    std::vector<MatrixXd> shifted, zero;
    for (int s = 0; s < 10; ++s) {
        MatrixXd x(nSpace, 1);
        for (int j = 0; j < nSpace; ++j) {
            x(j, 0) = 0.1 * std::sin(1.7 * s + j) + (j >= 2 && j <= 3 ? 5.0 : 0.0);
        }
        shifted.push_back(x);
        zero.push_back(MatrixXd::Constant(nSpace, 1, 0.1 * std::cos(0.9 * s)));
    }
    const SparseMatrix<int> adj = createChainAdjacency(nSpace);

    const ClusterPermutationTest oneSample = ClusterPermutationTest::oneSamplePermutationTest(shifted, adj, 3.0, 99, TestTail::Both);
    const ClusterPermutationTest fTest = ClusterPermutationTest::fTestPermutationTest({shifted, zero}, adj, 10.0, 99);
    for (const ClusterPermutationTest* result : {&oneSample, &fTest}) {
        MNE_VERIFY(!result->vecClusterPvals.empty());
        const double pMin = *std::min_element(result->vecClusterPvals.begin(), result->vecClusterPvals.end());
        // A random permutation can reproduce the observed labelling (sign flips all +1), so allow a few hits
        MNE_VERIFY2(pMin >= 1.0 / 100.0 && pMin <= 5.0 / 100.0, std::format("{}", pMin));
    }
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testClusterPvaluesIncludeTiedMaxima()
{
    // Checked with MNE-Python 1.13.2, permutation_cluster_1samp_test and permutation_cluster_test.
    // Each sign pattern gives two opposite-sign pairs with absolute t values 2 and 0.5.
    // The maximum absolute mass is always 4, tying the negative cluster and exceeding the positive one.
    const std::vector<MatrixXd> samples = {Vector4d::Constant(-1.0), Vector4d(-3.0, -3.0, 3.0, 3.0)};
    const auto oneSample = ClusterPermutationTest::oneSamplePermutationTest(samples, Adjacency::chain(4), 0.25, 8, TestTail::Both);
    compareValues(oneSample.matTObs, {-2.0, -2.0, 0.5, 0.5}, 1e-12);
    MNE_COMPARE(oneSample.matClusterIds, Vector4i(-1, -1, 1, 1));
    MNE_COMPARE(oneSample.vecClusterStats.size(), std::size_t(2));
    MNE_COMPARE(oneSample.vecClusterStats[0], 1.0);
    MNE_COMPARE(oneSample.vecClusterStats[1], -4.0);
    MNE_COMPARE(oneSample.vecClusterPvals, (std::vector<double>{1.0, 1.0}));

    // All six balanced labelings permute the same three F values. The vertex exactly at the
    // threshold is excluded, so the maximum cluster mass is always 8, never greater.
    const std::vector<MatrixXd> groupA = {Vector3d::Zero(), Vector3d(1.0, 3.0, 2.0)};
    const std::vector<MatrixXd> groupB = {Vector3d(2.0, 1.0, 3.0), Vector3d(3.0, 2.0, 1.0)};
    const auto fTest = ClusterPermutationTest::fTestPermutationTest({groupA, groupB}, Adjacency::chain(3), 0.5, 8);
    compareValues(fTest.matTObs, {8.0, 0.0, 0.5}, 1e-12);
    MNE_COMPARE(fTest.matClusterIds, Vector3i(1, 0, 0));
    MNE_COMPARE(fTest.vecClusterStats, std::vector<double>{8.0});
    MNE_COMPARE(fTest.vecClusterPvals, std::vector<double>{1.0});
}

//=============================================================================================================

MatrixXd TestStatsClusterPermutationTest::oracleObservations(int nObs, int offset, double shiftFirstThree, double shiftRest)
{
    MatrixXd x(nObs, 5);
    for (int s = 0; s < nObs; ++s) {
        for (int j = 0; j < 5; ++j) {
            const double t = s + offset;
            x(s, j) = std::sin(1.3 * t + 0.7 * j + 0.2 * t * j) + (j < 3 ? shiftFirstThree : shiftRest);
        }
    }
    return x;
}

//=============================================================================================================

MatrixXd TestStatsClusterPermutationTest::oracleSubject(int s, int group)
{
    // 6 vertices x 4 times; group < 0 is the one-sample data set with a positive and a negative bump
    MatrixXd x(6, 4);
    const int t0 = group < 0 ? s : s + 30 * group;
    for (int v = 0; v < 6; ++v) {
        for (int t = 0; t < 4; ++t) {
            double shift = 0.0;
            if (group < 0) {
                shift = ((v <= 2 && (t == 1 || t == 2)) ? 1.5 : 0.0) - ((v >= 4 && t == 3) ? 1.4 : 0.0);
            } else if (v < 3 && t > 0) {
                shift = 0.9 * group;
            }
            x(v, t) = 0.8 * std::sin(0.9 * t0 + 1.1 * v + 0.37 * t + 0.05 * t0 * v) + shift;
        }
    }
    return x;
}

//=============================================================================================================

void TestStatsClusterPermutationTest::compareValues(const MatrixXd& got, const std::vector<double>& expected, double tol)
{
    MNE_COMPARE(static_cast<int>(got.size()), static_cast<int>(expected.size()));
    for (int i = 0; i < static_cast<int>(expected.size()); ++i) {
        const double g = got.data()[i];
        MNE_VERIFY2(std::fabs(g - expected[i]) <= tol * std::max(1.0, std::fabs(expected[i])),
                    std::format("index {}: {:.12g} vs {:.12g}", i, g, expected[i]));
    }
}

//=============================================================================================================

mne::StringList TestStatsClusterPermutationTest::upperEdges(const SparseMatrix<int>& adjacency)
{
    mne::StringList edges;
    for (int k = 0; k < adjacency.outerSize(); ++k) {
        for (SparseMatrix<int>::InnerIterator it(adjacency, k); it; ++it) {
            if (it.row() < it.col() && it.value() != 0) {
                edges.push_back(std::format("{}-{}", it.row(), it.col()));
            }
        }
    }
    std::ranges::sort(edges);
    return edges;
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testPermutationTtestMatchesMne()
{
    // Reference values produced by mne.stats.permutation_t_test(X, n_permutations=10000, tail) (mne 1.11): with
    // 8 samples that is the exact test. X[i, j] = sin(1.1 i + 0.7 j) + 0.4 (j == 1) + 0.9 (j == 3).
    MatrixXd x(8, 5);
    for (int i = 0; i < 8; ++i)
        for (int j = 0; j < 5; ++j)
            x(i, j) = std::sin(1.1 * i + 0.7 * j) + (j == 1 ? 0.4 : 0.0) + (j == 3 ? 0.9 : 0.0);
    const std::vector<double> tObs = {0.570336573217, 2.36446106969, 0.74546251532, 3.7920759658, -0.317399308059};
    const std::vector<std::pair<TestTail, std::vector<double>>> cases = {
        {TestTail::Both, {0.9140625, 0.1875, 0.8359375, 0.0703125, 0.984375}},
        {TestTail::Right, {0.9140625, 0.1875, 0.8359375, 0.0703125, 1.0}},
        {TestTail::Left, {1.0, 1.0, 1.0, 1.0, 0.984375}}};
    for (const auto& [tail, pvals] : cases) {
        const TTest r = TTest::permutation(x, 10000, tail);
        compareValues(r.matTstat, tObs, 1e-9);
        compareValues(r.matPval, pvals, 1e-12);
        MNE_COMPARE(r.degreesOfFreedom, 7);
    }

    // Fewer permutations than sign flips: 49 random distinct flips plus the observed data, as in mne
    const TTest sampled = TTest::permutation(x, 50, TestTail::Both, 3);
    for (int j = 0; j < 5; ++j) {
        const double count = sampled.matPval(j) * 50.0;
        MNE_VERIFY(count >= 1.0 && count <= 50.0 && std::fabs(count - std::round(count)) < 1e-9);
    }
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testTtestsMatchScipy()
{
    const MatrixXd a = oracleObservations(9, 0, 0.6, 0.0);
    const MatrixXd b = oracleObservations(12, 20, 0.0, 0.0);
    MatrixXd p = a;
    for (int s = 0; s < 9; ++s) {
        for (int j = 0; j < 5; ++j) {
            p(s, j) -= 0.3 * std::cos(s + 1.7 * j) + 0.15;
        }
    }

    // mne.stats.ttest_1samp_no_p and ttest_ind_no_p (sigma=0) give the same t values without p.
    // scipy.stats.ttest_1samp(A, 0.25) / ttest_rel(A, P) / ttest_ind(A, B), alternative two-sided/less/greater
    const std::vector<double> tOne = {1.72357449612, 1.56814718017, 1.94780768253, -1.06363101376, -0.984430170265};
    const std::vector<double> tInd = {1.65862122237, 1.82881258626, 2.41803907298, -0.00604345427716, 0.0115994204498};
    const std::vector<std::pair<TestTail, std::vector<std::vector<double>>>> cases = {
        {TestTail::Both,
         {{0.123076383077, 0.155483847471, 0.0872873289603, 0.318544347626, 0.353736367667},
          {0.0287087666695, 0.237767250709, 0.138169331563, 0.0189591048384, 0.0556362253499},
          {0.113609656123, 0.0831697203862, 0.025816756409, 0.995241054318, 0.990866140445}}},
        {TestTail::Left,
         {{0.938461808462, 0.922258076265, 0.95635633552, 0.159272173813, 0.176868183834},
          {0.985645616665, 0.881116374645, 0.930915334219, 0.990520447581, 0.972181887325},
          {0.943195171939, 0.958415139807, 0.987091621795, 0.497620527159, 0.504566929778}}},
        {TestTail::Right,
         {{0.0615381915383, 0.0777419237353, 0.0436436644802, 0.840727826187, 0.823131816166},
          {0.0143543833348, 0.118883625355, 0.0690846657814, 0.00947955241922, 0.0278181126749},
          {0.0568048280615, 0.0415848601931, 0.0129083782045, 0.502379472841, 0.495433070222}}},
    };
    for (const auto& [tail, pvals] : cases) {
        const TTest one = TTest::oneSample(a, 0.25, tail);
        const TTest rel = TTest::paired(a, p, tail);
        const TTest ind = TTest::independent(a, b, tail);
        compareValues(one.matTstat, tOne, 1e-9);
        compareValues(ind.matTstat, tInd, 1e-9);
        compareValues(one.matPval, pvals[0], 1e-8);
        compareValues(rel.matPval, pvals[1], 1e-8);
        compareValues(ind.matPval, pvals[2], 1e-8);
        MNE_COMPARE(one.degreesOfFreedom, 8);
        MNE_COMPARE(ind.degreesOfFreedom, 19);
    }

    // Tails far below 1e-16 are kept, not rounded to zero: these 11 samples have t = +-1000 against 0
    // (scipy.stats.t.sf(1000, 10))
    MatrixXd steep(11, 2);
    for (int i = 0; i < 11; ++i) {
        steep(i, 0) = 1.0 + 0.001 * (i - 5);
        steep(i, 1) = -steep(i, 0);
    }
    const double tail = 1.2304123550866324e-26;
    for (const auto& [which, expected] : {std::pair{TestTail::Right, Vector2d(tail, 1.0)},
                                          std::pair{TestTail::Left, Vector2d(1.0, tail)},
                                          std::pair{TestTail::Both, Vector2d(2 * tail, 2 * tail)}}) {
        const TTest r = TTest::oneSample(steep, 0.0, which);
        MNE_VERIFY(std::abs(r.matTstat(0, 0) - 1000.0) < 1e-6);
        for (int j = 0; j < 2; ++j)
            MNE_VERIFY2(std::abs(r.matPval(0, j) / expected(j) - 1.0) < 1e-6, std::format("{}", r.matPval(0, j)));
    }
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testFtestMatchesScipy()
{
    // F(2, 2) has CDF x/(1+x); F(2, 1) has CDF 1 - 1/sqrt(1+2x).
    MNE_COMPARE(FTest::fCdf(-1.0, 2, 2), 0.0);
    MNE_COMPARE(FTest::fCdf(0.25, 2, 2), 0.2);
    MNE_COMPARE(FTest::fCdf(3.0, 2, 2), 0.75);
    MNE_VERIFY(std::abs(FTest::fCdf(1e18, 2, 1) - (1.0 - 1.0 / std::sqrt(1.0 + 2e18))) < 1e-15);
    MNE_COMPARE(FTest::fCdf(std::numeric_limits<double>::max(), 2, 1), 1.0);
    MNE_COMPARE(FTest::fCdf(std::numeric_limits<double>::infinity(), 2, 1), 1.0);
    // The one-degree Student distribution is Cauchy, including the lower tail.
    MNE_COMPARE(TTest::tCdf(-1.0, 1), 0.25);
    MNE_COMPARE(TTest::tCdf(1.0, 1), 0.75);

    const FTest f = FTest::oneWay({oracleObservations(9, 0, 0.6, 0.0),
                                   oracleObservations(12, 20, 0.0, 0.0),
                                   oracleObservations(7, 40, -0.4, -0.4)});
    // scipy.stats.f_oneway(A, B, C) (mne.stats.f_oneway gives the same F)
    compareValues(f.matFstat, {3.26506049737, 4.98140232876, 4.81577700322, 0.448234705424, 1.31099139905}, 1e-9);
    compareValues(f.matPval, {0.0549768233267, 0.0151067767683, 0.0170157211473, 0.643788367021, 0.287451432677}, 1e-8);
    MNE_COMPARE(f.dfBetween, 2);
    MNE_COMPARE(f.dfWithin, 25);

    // Far apart groups: scipy's p-value is the upper tail itself, not 1 - CDF rounded to zero
    MatrixXd group(5, 1);
    group << 0.0, 1.0, 2.0, 0.5, 1.5;
    const FTest far = FTest::oneWay({group, group.array() + 30.0, group.array() + 60.0});
    MNE_VERIFY(std::abs(far.matFstat(0, 0) - 7200.0) < 1e-8);
    MNE_VERIFY2(std::abs(far.matPval(0, 0) / 3.3322836e-19 - 1.0) < 1e-6, std::format("{}", far.matPval(0, 0)));
}

//=============================================================================================================

void TestStatsClusterPermutationTest::compareCorrections(std::span<const double> actual, std::initializer_list<double> expected)
{
    constexpr double kTolerance = 1e-14;
    MNE_COMPARE(actual.size(), expected.size());
    for (std::size_t i = 0; i < actual.size(); ++i) {
        const double reference = expected.begin()[i];
        MNE_VERIFY2(std::abs(actual[i] - reference) < kTolerance,
                    std::format("index {}: {} differs from {} by at least {}", i, actual[i], reference, kTolerance));
    }
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testCorrectionsMatchMne()
{
    // MNE-Python 1.13.2: bonferroni_correction and fdr_correction on two channels x four times, time fastest.
    // Holm is the closed-form running maximum of the sorted step-down products.
    constexpr double pv[] = {0.01, 0.04, 0.03, 0.2, 0.005, 0.5, 0.04, 0.9};
    using Method = MultipleComparisonCorrection::FdrMethod;
    using Mask = MultipleComparisonCorrection::RejectMask;
    Mask reject;
    compareCorrections(MultipleComparisonCorrection::bonferroni(pv, 0.05, &reject), {0.08, 0.32, 0.24, 1, 0.04, 1, 0.32, 1});
    MNE_COMPARE(reject, (Mask{0, 0, 0, 0, 1, 0, 0, 0}));
    compareCorrections(MultipleComparisonCorrection::holmBonferroni(pv), {0.07, 0.2, 0.18, 0.6, 0.04, 1, 0.2, 1});
    compareCorrections(MultipleComparisonCorrection::fdr(pv, 0.05, Method::Independent, &reject),
                       {0.04, 0.064, 0.064, 0.26666666666666666, 0.04, 0.5714285714285714, 0.064, 0.9});
    MNE_COMPARE(reject, (Mask{1, 0, 0, 0, 1, 0, 0, 0}));
    compareCorrections(MultipleComparisonCorrection::fdr(pv, 0.05, Method::NegativelyCorrelated, &reject),
                       {0.10871428571428571, 0.17394285714285715, 0.17394285714285715, 0.7247619047619048, 0.10871428571428571, 1, 0.17394285714285715, 1});
    MNE_COMPARE(reject, Mask(8, 0));
    MultipleComparisonCorrection::fdr(pv, 0.02, Method::Independent, &reject);
    MNE_COMPARE(reject, Mask(8, 0));

    // Step-up: 0.02 fails its own bound (1/3 * 0.05) but is rejected with the later 0.021.
    constexpr double stepUp[] = {0.03, 0.021, 0.02};
    MultipleComparisonCorrection::fdr(stepUp, 0.05, Method::Independent, &reject);
    MNE_COMPARE(reject, Mask(3, 1));
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testCombineAdjacencyMatchesMne()
{
    // Reference values produced by mne.stats.combine_adjacency(3, A, 2) (mne 1.11), A with edges 0-1, 1-2, 1-3:
    // 24 x 24, diagonal set, these upper off-diagonal edges.
    SparseMatrix<int> a(4, 4);
    for (const auto& [i, j] : {std::pair{0, 1}, std::pair{1, 2}, std::pair{1, 3}}) {
        a.insert(i, j) = 1;
        a.insert(j, i) = 1;
    }
    const SparseMatrix<int> g = Adjacency::combine({Adjacency::chain(3), a, Adjacency::chain(2)});
    MNE_COMPARE(g.rows(), Eigen::Index(24));
    MNE_COMPARE(g.nonZeros(), Eigen::Index(116));
    for (int k = 0; k < 24; ++k)
        MNE_COMPARE(g.coeff(k, k), 1);
    MNE_COMPARE(mne::join(upperEdges(g), " "),
                std::string("0-1 0-2 0-8 1-3 1-9 10-11 10-12 10-14 10-18 11-13 11-15 11-19 12-13 12-20 13-21 14-15 14-22 15-23 16-17 16-18 17-19 18-19 18-20 18-22 19-21 19-23 2-10 2-3 2-4 2-6 20-21 22-23 3-11 3-5 3-7 4-12 4-5 5-13 6-14 6-7 7-15 8-10 8-16 8-9 9-11 9-17"));
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testTrisAdjacencyMatchesMne()
{
    MatrixX3i tris(4, 3);
    tris << 0, 1, 2, 1, 3, 2, 2, 3, 4, 3, 5, 4;
    // spatial_src_adjacency and spatio_temporal_src_adjacency build these from a source space's triangles.
    // mne.spatial_tris_adjacency(tris)
    MNE_COMPARE(mne::join(upperEdges(Adjacency::fromSourceSpace(tris, 6)), " "), std::string("0-1 0-2 1-2 1-3 2-3 2-4 3-4 3-5 4-5"));
    // mne.spatio_temporal_tris_adjacency(tris, 4), re-indexed from t*nV+v to MNE-CPP's v*nT+t
    mne::StringList expected = mne::split("0-1 0-4 0-8 1-2 1-5 1-9 2-3 2-6 2-10 3-7 3-11 4-5 4-8 4-12 5-6 5-9 5-13 6-7 6-10 6-14 7-11 7-15 8-9 8-12 8-16 9-10 9-13 9-17 10-11 10-14 10-18 11-15 11-19 12-13 12-16 12-20 13-14 13-17 13-21 14-15 14-18 14-22 15-19 15-23 16-17 16-20 17-18 17-21 18-19 18-22 19-23 20-21 21-22 22-23", ' ');
    std::ranges::sort(expected);
    MNE_COMPARE(upperEdges(Adjacency::fromSourceSpaceTemporal(tris, 6, 4)), expected);

    // Channels at x = 0, 1, 2, 3 and 10: neighbours lie within 3x the median nearest-neighbour distance
    mne::Info info;
    for (const float x : {0.0f, 1.0f, 2.0f, 3.0f, 10.0f}) {
        mne::ChannelInfo ch;
        ch.ch_name = std::format("EEG{}", static_cast<int>(x));
        ch.chpos.r0 = Eigen::Vector3f(x, 0.0f, 0.0f);
        info.chs.push_back(ch);
    }
    MNE_COMPARE(mne::join(upperEdges(Adjacency::fromChannelPositions(info)), " "), std::string("0-1 0-2 0-3 1-2 1-3 2-3"));
    // An even number of picks takes the mean of the middle two: median(1, 1, 1, 8) = 1
    MNE_COMPARE(mne::join(upperEdges(Adjacency::fromChannelPositions(info, {"EEG0", "EEG1", "EEG2", "EEG10"})), " "), std::string("0-1 0-2 1-2"));
    MNE_COMPARE(mne::join(upperEdges(Adjacency::fromChannelPositions(info, {"EEG0", "EEG10"})), " "), std::string("0-1"));
    MNE_COMPARE(Adjacency::fromChannelPositions(info, {"MEG 0111"}).rows(), 0);
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testTfceMatchesMne()
{
    MatrixX3i tris(4, 3);
    tris << 0, 1, 2, 1, 3, 2, 2, 3, 4, 3, 5, 4;
    const SparseMatrix<int> adj = Adjacency::fromSourceSpace(tris, 6);
    MatrixXd x(6, 1);
    x << 3.0, 2.2, -1.4, 0.7, -2.6, 1.9;
    // mne main (#14286): dh = max|x| / (nSteps + 1); _find_clusters(x, dict(start=dh, step=dh), tail=0, adjacency)
    // scores * sign(x), as permutation_cluster_test returns them
    const std::vector<std::pair<int, std::vector<double>>> cases = {
        {4, {7.85911168314365, 4.403111683143649, -1.5273506473629428, 0.432, -6.9273506473629425, 3.2399999999999993}},
        {100, {10.429225992540047, 5.174281078383893, -1.323811321249914, 0.2266289171805132, -6.2395204198531395, 2.349833689378152}}};
    for (const auto& [nSteps, expected] : cases) {
        const MatrixXd scores = ClusterPermutationTest::tfce(x, adj, 0.5, 2.0, nSteps);
        for (int v = 0; v < 6; ++v) {
            MNE_VERIFY2(std::fabs(scores(v, 0) - expected[v]) < 1e-9,
                        std::format("{} steps, vertex {}: {:.12g} vs {:.12g}", nSteps, v, scores(v, 0), expected[v]));
        }
    }
    MNE_COMPARE(ClusterPermutationTest::tfce(MatrixXd::Zero(6, 1), adj, 0.5, 2.0, 4), MatrixXd::Zero(6, 1).eval());
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testClusterThresholdMatchesMne()
{
    // mne's automatic threshold for a paired/one-sample test with 9 subjects at p = 0.05:
    // -scipy.stats.t.ppf(0.05 / (1 + (tail == 0)), 8), i.e. the one-tailed quantile for a one-tailed test
    std::vector<MatrixXd> a, b;
    for (int s = 0; s < 9; ++s) {
        a.push_back(oracleSubject(s, -1));
        b.push_back(MatrixXd::Constant(6, 4, 0.1 * std::cos(s)));
    }
    MatrixX3i tris(4, 3);
    tris << 0, 1, 2, 1, 3, 2, 2, 3, 4, 3, 5, 4;
    const SparseMatrix<int> adj = Adjacency::fromSourceSpace(tris, 6);
    const std::vector<std::pair<TestTail, double>> cases = {
        {TestTail::Both, 2.3060041352}, {TestTail::Right, 1.85954803752}, {TestTail::Left, 1.85954803752}};
    for (const auto& [tail, expected] : cases) {
        const ClusterPermutationTest r = ClusterPermutationTest::permutationTest(a, b, adj, 8, 0.05, 0.05, tail);
        MNE_VERIFY2(std::fabs(r.clusterThreshold - expected) < 1e-8,
                    std::format("tail {}: {:.12g} vs {:.12g}", static_cast<int>(tail), r.clusterThreshold, expected));
    }
}

//=============================================================================================================

void TestStatsClusterPermutationTest::testClusterSumsMatchMne()
{
    MatrixX3i tris(4, 3);
    tris << 0, 1, 2, 1, 3, 2, 2, 3, 4, 3, 5, 4;
    const SparseMatrix<int> adj = Adjacency::fromSourceSpaceTemporal(tris, 6, 4);

    std::vector<MatrixXd> x;
    x.reserve(10);
    for (int s = 0; s < 10; ++s) {
        x.push_back(oracleSubject(s, -1));
    }
    // With this spatio-temporal adjacency these are spatio_temporal_cluster_1samp_test and
    // spatio_temporal_cluster_test. mne.stats.permutation_cluster_1samp_test(X, threshold=+-2, adjacency, tail):
    // T_obs and sorted cluster sums
    const std::vector<double> tObs = {0.771372356921, 9.09236914862, 9.12936151371, 0.881500872446, 0.754460971088,
                                      8.51877013753, 8.08572445253, -0.185388348512, -0.338456122904, 7.50688531999,
                                      7.61210535246, -0.916448350028, -0.778289560636, -0.653600837936, -0.444949805677,
                                      -0.199903537471, -0.040595395669, 0.159587916852, 0.351235431264, -7.23003113546,
                                      0.395060347363, 0.420482170674, 0.377301852783, -7.17373102444};
    const std::vector<std::pair<TestTail, std::vector<double>>> cases = {
        {TestTail::Both, {-14.4037621599, 49.9452159248}},
        {TestTail::Right, {49.9452159248}},
        {TestTail::Left, {-14.4037621599}}};
    for (const auto& [tail, sums] : cases) {
        const ClusterPermutationTest r = ClusterPermutationTest::oneSamplePermutationTest(x, adj, 2.0, 16, tail);
        MatrixXd t = r.matTObs.transpose();
        compareValues(t, tObs, 1e-9);
        std::vector<double> got = r.vecClusterStats;
        std::sort(got.begin(), got.end());
        compareValues(Map<const VectorXd>(got.data(), static_cast<Eigen::Index>(got.size())), sums, 1e-9);
    }

    std::vector<std::vector<MatrixXd>> groups(3);
    for (int g = 0; g < 3; ++g) {
        for (int s = 0; s < 6 + g; ++s) {
            groups[g].push_back(oracleSubject(s, g));
        }
    }
    // mne.stats.permutation_cluster_test(G, threshold=3.0, adjacency): F_obs and cluster sums
    const std::vector<double> fObs = {0.122091241775, 12.21778446, 12.0920791162, 12.7596845925, 0.171483156373,
                                      17.5415105767, 18.2858687168, 18.5837096342, 0.0566795808527, 16.7234322352,
                                      16.8590695231, 16.825753784, 0.0997493216428, 0.129763992525, 0.134809137764,
                                      0.114705164553, 0.258164415407, 0.13778022901, 0.080932742813, 0.115000719816,
                                      0.0986159899017, 0.0608399265322, 0.164234048009, 0.354486410202};
    const ClusterPermutationTest f = ClusterPermutationTest::fTestPermutationTest(groups, adj, 3.0, 16);
    MatrixXd ft = f.matTObs.transpose();
    compareValues(ft, fObs, 1e-9);
    MNE_COMPARE(f.vecClusterStats.size(), std::size_t(1));
    MNE_VERIFY(std::fabs(f.vecClusterStats[0] - 141.888892639) < 1e-7);
}

//=============================================================================================================

void TestStatsClusterPermutationTest::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestStatsClusterPermutationTest, MNE_TEST(testTtestOneSample), MNE_TEST(testTtestOneSampleZeroMean), MNE_TEST(testTtestPaired), MNE_TEST(testTtestIndependent), MNE_TEST(testTtestDegreesOfFreedom), MNE_TEST(testFtestOneWay), MNE_TEST(testFtestEqualGroups), MNE_TEST(testFtestDegreesOfFreedom), MNE_TEST(testBonferroni), MNE_TEST(testHolmBonferroni), MNE_TEST(testFdr), MNE_TEST(testCorrectionBounds), MNE_TEST(testClusterPermutationBasic), MNE_TEST(testClusterPermutationNullDistribution), MNE_TEST(testClusterPermutationStrongEffect), MNE_TEST(testClusterPvalueFloorOneSampleAndFtest), MNE_TEST(testClusterPvaluesIncludeTiedMaxima), MNE_TEST(testTtestsMatchScipy), MNE_TEST(testPermutationTtestMatchesMne), MNE_TEST(testFtestMatchesScipy), MNE_TEST(testCorrectionsMatchMne), MNE_TEST(testTrisAdjacencyMatchesMne), MNE_TEST(testCombineAdjacencyMatchesMne), MNE_TEST(testClusterThresholdMatchesMne), MNE_TEST(testTfceMatchesMne), MNE_TEST(testClusterSumsMatchMne))
