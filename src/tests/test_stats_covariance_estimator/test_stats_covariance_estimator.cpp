//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_stats_covariance_estimator.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April, 2026
 * @brief    Covariance estimators and cross-validation on synthetic data with known covariance structure.
 *           Reference: Ledoit & Wolf (2004), "A well-conditioned estimator for
 *           large-dimensional covariance matrices".
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/core/info.h>
#include <mne/stats/covariance_estimation.h>
#include <mne/stats/covariance_estimator.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Cholesky>
#include <Eigen/Eigenvalues>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <format>
#include <map>
#include <random>
#include <stdexcept>
#include <string>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

namespace
{

Info sensor_info(const StringList& types)
{
    Info info;
    info.nchan = static_cast<int>(types.size());
    std::map<std::string, std::string> mapping;
    for (const auto& type : types) {
        auto& channel = info.chs.emplace_back();
        channel.ch_name = std::format("{} {}", type, info.chs.size());
        info.ch_names.push_back(channel.ch_name);
        mapping.emplace(channel.ch_name, type);
    }
    MNE_CHECK(info.set_channel_types(mapping).has_value());
    return info;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestStatsCovarianceEstimator
 *
 * @brief Tests for regularised covariance estimation and method selection.
 */
class TestStatsCovarianceEstimator
{
public:
    void initTestCase();

    // Ledoit-Wolf tests
    void testLedoitWolfShrinkageRange();
    void testLedoitWolfPositiveDefinite();
    void testLedoitWolfFullRankData();
    void testLedoitWolfRankDeficient();
    void testLedoitWolfConditionNumber();
    void testLedoitWolfSymmetry();
    void testLedoitWolfDimensions();
    void testLedoitWolfIdentityLimit();

    // OAS tests
    void testOasShrinkageRange();
    void testOasPositiveDefinite();
    void testOasSymmetry();

    // Diagonal fixed tests
    void testDiagFixedPositiveDefinite();
    void testDiagFixedIncreasedDiagonal();

    // PCA tests
    void testPcaDimensions();
    void testPcaAutoRank();
    void testPcaExplicitRank();
    void testPcaSymmetry();

    // Factor Analysis tests
    void testFactorAnalysisDimensions();
    void testFactorAnalysisSymmetry();
    void testFactorAnalysisPositiveDefinite();

    // Auto-select tests
    void testAutoSelectReturnsValid();
    void testAutoSelectMethodIndex();
    void testAutoSelectLeaveOneOut();
    void testAutoSelectInsufficientData();

    // Log-likelihood tests
    void testGaussianLogLikelihoodFinite();

    // Templates
    void testShrinkageInSensorUnits();
    void testShrinkageWithoutContrast();
    void testTemplatesEstimateInFloat();
    void testFactorAnalysisModelParts();

    void testMixedSensorRegularisation();
    void testOpticalScaling();
    void testRankSelection();
    void testSingularFolds();
    void testLowRankCandidates();

    void cleanupTestCase();

private:
    MatrixXd generateGaussianData(int nChannels, int nSamples, unsigned int seed = 42) const;
    MatrixXd generateRankDeficientData(int nChannels, int nSamples, int rank, unsigned int seed = 42) const;
};

//=============================================================================================================

void TestStatsCovarianceEstimator::initTestCase()
{
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testLedoitWolfShrinkageRange()
{
    // Shrinkage coefficient alpha must be in [0, 1]
    MatrixXd data = generateGaussianData(20, 100);
    auto [cov, alpha] = CovarianceEstimator::ledoitWolf(data);
    MNE_VERIFY2(alpha >= 0.0 && alpha <= 1.0,
                std::format("Shrinkage alpha={}, expected [0,1]", alpha));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testLedoitWolfPositiveDefinite()
{
    // Result must be positive definite (all eigenvalues > 0)
    MatrixXd data = generateGaussianData(30, 200);
    auto [cov, alpha] = CovarianceEstimator::ledoitWolf(data);

    SelfAdjointEigenSolver<MatrixXd> solver(cov);
    double minEig = solver.eigenvalues().minCoeff();
    MNE_VERIFY2(minEig > 0.0,
                std::format("Min eigenvalue={}, expected > 0", minEig));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testLedoitWolfFullRankData()
{
    // With n_samples >> n_channels and well-structured Toeplitz covariance,
    // alpha should be small (sample covariance is already well-conditioned)
    int p = 10;
    int n = 5000;

    // Generate Toeplitz-correlated data: Sigma(i,j) = 0.8^|i-j|
    std::mt19937 gen(42);
    std::normal_distribution<> dist(0.0, 1.0);

    MatrixXd trueCov = MatrixXd::Identity(p, p);
    for (int i = 0; i < p; ++i)
        for (int j = 0; j < p; ++j)
            trueCov(i, j) = std::pow(0.8, std::abs(i - j));

    Eigen::LLT<MatrixXd> llt(trueCov);
    MatrixXd L = llt.matrixL();

    MatrixXd whitenoise(p, n);
    for (int i = 0; i < p; ++i)
        for (int j = 0; j < n; ++j)
            whitenoise(i, j) = dist(gen);

    MatrixXd data = L * whitenoise;
    data.colwise() -= data.rowwise().mean();

    auto [cov, alpha] = CovarianceEstimator::ledoitWolf(data);

    MNE_VERIFY2(alpha < 0.3,
                std::format("For Toeplitz-structured data, alpha={} should be small", alpha));

    // Output covariance should closely match the true structure
    double maxDiff = (cov - trueCov).cwiseAbs().maxCoeff();
    MNE_VERIFY2(maxDiff < 0.5,
                std::format("Estimated cov should match Toeplitz, maxDiff={}", maxDiff));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testLedoitWolfRankDeficient()
{
    // With rank < n_channels, alpha should be closer to 1
    // (heavy shrinkage needed to regularize)
    int nCh = 64;
    int nSamples = 40; // fewer samples than channels → severely rank-deficient
    MatrixXd data = generateRankDeficientData(nCh, nSamples, 30);
    auto [cov, alpha] = CovarianceEstimator::ledoitWolf(data);

    // Verify result is still positive definite
    SelfAdjointEigenSolver<MatrixXd> solver(cov);
    double minEig = solver.eigenvalues().minCoeff();
    MNE_VERIFY2(minEig > 0.0,
                std::format("Rank-deficient: min eigenvalue={}, expected > 0", minEig));

    // Alpha should be substantial for rank-deficient data
    MNE_VERIFY2(alpha > 0.1,
                std::format("Rank-deficient data should have alpha > 0.1, got {}", alpha));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testLedoitWolfConditionNumber()
{
    // Ledoit-Wolf should produce a well-conditioned covariance matrix
    // even for data with very high sample covariance condition number
    int nCh = 64;
    int nSamples = 50;
    MatrixXd data = generateRankDeficientData(nCh, nSamples, 30);
    auto [cov, alpha] = CovarianceEstimator::ledoitWolf(data);

    SelfAdjointEigenSolver<MatrixXd> solver(cov);
    double maxEig = solver.eigenvalues().maxCoeff();
    double minEig = solver.eigenvalues().minCoeff();
    double condNum = maxEig / minEig;

    MNE_VERIFY2(condNum < 1e6,
                std::format("Condition number={}, expected < 1e6", condNum));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testLedoitWolfSymmetry()
{
    // Output covariance must be symmetric
    MatrixXd data = generateGaussianData(20, 100);
    auto [cov, alpha] = CovarianceEstimator::ledoitWolf(data);

    double asymmetry = (cov - cov.transpose()).norm();
    MNE_VERIFY2(asymmetry < 1e-12,
                std::format("Asymmetry norm={}, expected ~0", asymmetry));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testLedoitWolfDimensions()
{
    // Output dimensions must match n_channels × n_channels
    int nCh = 25;
    MatrixXd data = generateGaussianData(nCh, 200);
    auto [cov, alpha] = CovarianceEstimator::ledoitWolf(data);

    MNE_COMPARE(cov.rows(), nCh);
    MNE_COMPARE(cov.cols(), nCh);
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testLedoitWolfIdentityLimit()
{
    // For large n_samples with i.i.d. standard normal data, the shrinkage
    // target is trace(S)/p * I ≈ I, and alpha ≈ 0, so result ≈ sample cov ≈ I
    MatrixXd data = generateGaussianData(10, 10000);
    auto [cov, alpha] = CovarianceEstimator::ledoitWolf(data);

    // Diagonal should be close to 1.0
    for (int i = 0; i < 10; ++i) {
        MNE_VERIFY2(std::abs(cov(i, i) - 1.0) < 0.1,
                    std::format("Diagonal({})={}, expected ~1.0", i, cov(i, i)));
    }
}

//=============================================================================================================
// OAS tests
//=============================================================================================================

void TestStatsCovarianceEstimator::testOasShrinkageRange()
{
    MatrixXd data = generateGaussianData(20, 100);
    auto [cov, rho] = CovarianceEstimator::oas(data);
    MNE_VERIFY2(rho >= 0.0 && rho <= 1.0,
                std::format("OAS rho={}, expected [0,1]", rho));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testOasPositiveDefinite()
{
    MatrixXd data = generateGaussianData(30, 200);
    auto [cov, rho] = CovarianceEstimator::oas(data);

    SelfAdjointEigenSolver<MatrixXd> solver(cov);
    double minEig = solver.eigenvalues().minCoeff();
    MNE_VERIFY2(minEig > 0.0,
                std::format("OAS min eigenvalue={}, expected > 0", minEig));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testOasSymmetry()
{
    MatrixXd data = generateGaussianData(20, 100);
    auto [cov, rho] = CovarianceEstimator::oas(data);
    double asymmetry = (cov - cov.transpose()).norm();
    MNE_VERIFY2(asymmetry < 1e-12,
                std::format("OAS asymmetry={}", asymmetry));
}

//=============================================================================================================
// Diagonal fixed tests
//=============================================================================================================

void TestStatsCovarianceEstimator::testDiagFixedPositiveDefinite()
{
    MatrixXd data = generateRankDeficientData(64, 40, 30);
    auto [cov, reg] = CovarianceEstimator::diagonalFixed(data, 0.1);

    SelfAdjointEigenSolver<MatrixXd> solver(cov);
    double minEig = solver.eigenvalues().minCoeff();
    MNE_VERIFY2(minEig > 0.0,
                std::format("DiagFixed min eigenvalue={}", minEig));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testDiagFixedIncreasedDiagonal()
{
    MatrixXd data = generateGaussianData(10, 200);
    auto [covBase, reg0] = CovarianceEstimator::diagonalFixed(data, 0.0);
    auto [covReg, reg1] = CovarianceEstimator::diagonalFixed(data, 0.2);

    // Diagonal elements should be larger with regularisation
    for (int i = 0; i < 10; ++i) {
        MNE_VERIFY2(covReg(i, i) >= covBase(i, i),
                    std::format("DiagFixed: reg diagonal({})={} < base={}", i, covReg(i, i), covBase(i, i)));
    }
}

//=============================================================================================================
// PCA tests
//=============================================================================================================

void TestStatsCovarianceEstimator::testPcaDimensions()
{
    int nCh = 20;
    MatrixXd data = generateGaussianData(nCh, 200);
    auto [cov, rank] = CovarianceEstimator::pca(data);
    MNE_COMPARE(cov.rows(), nCh);
    MNE_COMPARE(cov.cols(), nCh);
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testPcaAutoRank()
{
    // Rank-deficient data → PCA auto-rank should detect the true rank
    int nCh = 30;
    int trueRank = 10;
    MatrixXd data = generateRankDeficientData(nCh, 200, trueRank);
    auto [cov, detectedRank] = CovarianceEstimator::pca(data);

    MNE_VERIFY2(static_cast<int>(detectedRank) <= trueRank + 2,
                std::format("PCA auto rank={}, true rank={}", detectedRank, trueRank));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testPcaExplicitRank()
{
    int nCh = 20;
    int explicitRank = 5;
    MatrixXd data = generateGaussianData(nCh, 200);
    auto [cov, rank] = CovarianceEstimator::pca(data, explicitRank);

    MNE_COMPARE(static_cast<int>(rank), explicitRank);

    // Check that the effective rank is <= explicitRank
    SelfAdjointEigenSolver<MatrixXd> solver(cov);
    int nonZero = 0;
    double maxEig = solver.eigenvalues().maxCoeff();
    for (int i = 0; i < nCh; ++i) {
        if (solver.eigenvalues()(i) > maxEig * 1e-10)
            ++nonZero;
    }
    MNE_COMPARE(nonZero, explicitRank);
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testPcaSymmetry()
{
    MatrixXd data = generateGaussianData(15, 100);
    auto [cov, rank] = CovarianceEstimator::pca(data);
    double asymmetry = (cov - cov.transpose()).norm();
    MNE_VERIFY2(asymmetry < 1e-12,
                std::format("PCA asymmetry={}", asymmetry));
}

//=============================================================================================================
// Factor Analysis tests
//=============================================================================================================

void TestStatsCovarianceEstimator::testFactorAnalysisDimensions()
{
    int nCh = 15;
    MatrixXd data = generateGaussianData(nCh, 300);
    auto [cov, ll] = CovarianceEstimator::factorAnalysis(data, 3);
    MNE_COMPARE(cov.rows(), nCh);
    MNE_COMPARE(cov.cols(), nCh);
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testFactorAnalysisSymmetry()
{
    MatrixXd data = generateGaussianData(10, 200);
    auto [cov, ll] = CovarianceEstimator::factorAnalysis(data, 3);
    double asymmetry = (cov - cov.transpose()).norm();
    MNE_VERIFY2(asymmetry < 1e-12,
                std::format("FA asymmetry={}", asymmetry));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testFactorAnalysisPositiveDefinite()
{
    MatrixXd data = generateGaussianData(15, 300);
    auto [cov, ll] = CovarianceEstimator::factorAnalysis(data, 3);

    SelfAdjointEigenSolver<MatrixXd> solver(cov);
    double minEig = solver.eigenvalues().minCoeff();
    MNE_VERIFY2(minEig > 0.0,
                std::format("FA min eigenvalue={}", minEig));
}

//=============================================================================================================
// Auto-select tests
//=============================================================================================================

void TestStatsCovarianceEstimator::testAutoSelectReturnsValid()
{
    MatrixXd data = generateGaussianData(10, 200);
    auto [cov, bestMethod] = CovarianceEstimator::autoSelect(data, 3);

    // Must be positive semi-definite and symmetric
    MNE_COMPARE(cov.rows(), static_cast<Eigen::Index>(10));
    MNE_COMPARE(cov.cols(), static_cast<Eigen::Index>(10));
    double asymmetry = (cov - cov.transpose()).norm();
    MNE_VERIFY2(asymmetry < 1e-10,
                std::format("Auto-select asymmetry={}", asymmetry));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testAutoSelectMethodIndex()
{
    MatrixXd data = generateGaussianData(10, 200);
    auto [cov, bestMethod] = CovarianceEstimator::autoSelect(data, 3);

    int method = static_cast<int>(bestMethod);
    MNE_VERIFY2(method >= 0 && method <= 5,
                std::format("Auto-select method={}, expected [0,5]", method));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testAutoSelectLeaveOneOut()
{
    // One pair of ±1 µV on the first channel, then pairs of ±b µV on the second.
    // Every training second moment is diagonal: (1, (n-2)b²)/(n-1) or (2, (n-3)b²)/(n-1).
    // For fitted variances v, minimise mean(log(v1*v2) + x1²/v1 + x2²/v2) over the held-out samples.
    struct Case
    {
        int n;
        double b;
        int method;
        double variance1;
        double variance2;
    };
    const Case cases[] = {
        {6, 1, 2, 0.5, 0.5},                     // OAS: 0.613706 vs 0.980014 for Ledoit-Wolf
        {6, 2, 3, 29.0 / 60, 169.0 / 60},        // Diagonal fixed: 2.234975 vs 2.577023 for Ledoit-Wolf
        {10, 4, 1, 829.0 / 1575, 19646.0 / 1575} // Ledoit-Wolf: 3.616682 vs 3.655290 for diagonal fixed
    };
    for (const auto& [n, b, method, variance1, variance2] : cases) {
        MatrixXd samples = MatrixXd::Zero(2, n);
        samples(0, 0) = 1;
        samples(0, 1) = -1;
        for (int i = 2; i < n; i += 2) {
            samples(1, i) = b;
            samples(1, i + 1) = -b;
        }
        const auto [cov, selected] = CovarianceEstimator::autoSelect(samples * 1e-6, n);
        MNE_COMPARE(selected, static_cast<double>(method));
        MatrixXd expected(2, 2);
        expected << variance1, 0, 0, variance2;
        MNE_VERIFY((cov * 1e12).isApprox(expected, 1e-12));
    }
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testAutoSelectInsufficientData()
{
    MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, CovarianceEstimator::autoSelect(MatrixXd::Zero(2, 0)));
    MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, CovarianceEstimator::autoSelect(MatrixXd::Zero(2, 1)));
    MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, CovarianceEstimator::autoSelect(MatrixXd::Zero(0, 4)));
}

//=============================================================================================================
// Log-likelihood tests
//=============================================================================================================

void TestStatsCovarianceEstimator::testGaussianLogLikelihoodFinite()
{
    MatrixXd data = generateGaussianData(10, 200);
    MatrixXd cov = (data * data.transpose()) / 200.0;
    cov.diagonal().array() += 1e-6; // ensure invertible

    double ll = CovarianceEstimator::gaussianLogLikelihood(data, cov);
    MNE_VERIFY2(std::isfinite(ll),
                std::format("Log-likelihood={}, expected finite", ll));
    MNE_VERIFY2(ll < 0.0,
                std::format("Log-likelihood={}, expected negative", ll));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testShrinkageInSensorUnits()
{
    // In units of the sensor scale squared, S = [[1, 1], [1, 5]], tr S = 6, ||S||² = 28.
    // Sum of fourth powers of sample norms = 416: LW = (416/8 - 28)/(8 * (28 - 18)),
    // OAS = (28 + 36)/(9 * (28 - 18)). Neither coefficient depends on the unit.
    MatrixXd samples(2, 8);
    samples << 1, -1, 1, -1, 1, -1, 1, -1,
        3, 1, -1, -3, 3, 1, -1, -3;
    MatrixXd expectedLw(2, 2);
    expectedLw << 1.6, 0.7, 0.7, 4.4;
    MatrixXd expectedOas(2, 2);
    expectedOas << 109, 13, 13, 161;
    expectedOas /= 45.0;
    for (const double unit : {1.0, 1e-6, 1e-13}) {
        const MatrixXd data = samples * unit;
        const auto [lw, alpha] = CovarianceEstimator::ledoitWolf(data);
        const auto [oas, rho] = CovarianceEstimator::oas(data);
        MNE_COMPARE(alpha, 0.3);
        MNE_COMPARE(rho, 32.0 / 45.0);
        MNE_VERIFY((lw / (unit * unit)).isApprox(expectedLw, 1e-12));
        MNE_VERIFY((oas / (unit * unit)).isApprox(expectedOas, 1e-12));

        const MatrixXf dataF = data.cast<float>();
        const auto lwF = ledoit_wolf_covariance(dataF);
        const auto oasF = oas_covariance(dataF);
        MNE_VERIFY(std::abs(lwF.shrinkage - 0.3) < 1e-6);
        MNE_VERIFY(std::abs(oasF.shrinkage - 32.0 / 45.0) < 1e-6);
        MNE_VERIFY((lwF.covariance.cast<double>() / (unit * unit)).isApprox(expectedLw, 1e-6));
        MNE_VERIFY((oasF.covariance.cast<double>() / (unit * unit)).isApprox(expectedOas, 1e-6));
    }
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testShrinkageWithoutContrast()
{
    MatrixXd single(1, 2);
    single << -2, 2;
    const auto [lw, alpha] = CovarianceEstimator::ledoitWolf(single);
    const auto [oas, rho] = CovarianceEstimator::oas(single);
    MNE_COMPARE(alpha, 0.0);
    MNE_COMPARE(rho, 0.0);
    MNE_COMPARE(lw(0, 0), 4.0);
    MNE_COMPARE(oas(0, 0), 4.0);

    MatrixXd isotropic(2, 4);
    isotropic << 1, -1, 1, -1, 1, 1, -1, -1;
    const auto lwIso = ledoit_wolf_covariance(isotropic);
    const auto oasIso = oas_covariance(isotropic);
    MNE_COMPARE(lwIso.shrinkage, 0.0);
    MNE_COMPARE(oasIso.shrinkage, 1.0);
    MNE_VERIFY(lwIso.covariance.isIdentity());
    MNE_VERIFY(oasIso.covariance.isIdentity());

    const MatrixXd silent = MatrixXd::Zero(2, 4);
    const auto lwZero = ledoit_wolf_covariance(silent);
    const auto oasZero = oas_covariance(silent);
    MNE_COMPARE(lwZero.shrinkage, 0.0);
    MNE_COMPARE(oasZero.shrinkage, 1.0);
    MNE_VERIFY(lwZero.covariance.isZero());
    MNE_VERIFY(oasZero.covariance.isZero());
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testTemplatesEstimateInFloat()
{
    // An embedded target estimates float data in float, close to the double estimate
    const MatrixXd data = generateGaussianData(12, 300);
    const MatrixXf dataF = data.cast<float>();

    const ShrunkCovariance<float> lw = ledoit_wolf_covariance(dataF);
    const ShrunkCovariance<float> oas = oas_covariance(dataF);
    const FactorAnalysisCovariance<float> fa = factor_analysis_covariance(dataF, 3, 30, 0.0f); // the same iterations in both
    const auto [lwRef, alphaRef] = CovarianceEstimator::ledoitWolf(data);
    const auto [oasRef, rhoRef] = CovarianceEstimator::oas(data);
    const MatrixXd faRef = factor_analysis_covariance(data, 3, 30, 0.0).covariance;

    MNE_VERIFY((lw.covariance.cast<double>() - lwRef).norm() < 1e-4 * lwRef.norm());
    MNE_VERIFY(std::abs(lw.shrinkage - alphaRef) < 1e-4);
    MNE_VERIFY((oas.covariance.cast<double>() - oasRef).norm() < 1e-4 * oasRef.norm());
    MNE_VERIFY(std::abs(oas.shrinkage - rhoRef) < 1e-4);
    MNE_VERIFY((fa.covariance.cast<double>() - faRef).norm() < 1e-3 * faRef.norm());
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testFactorAnalysisModelParts()
{
    const MatrixXd data = generateGaussianData(8, 400);
    const FactorAnalysisCovariance<double> fa = factor_analysis_covariance(data, 2);

    MNE_COMPARE(fa.loadings.rows(), 8);
    MNE_COMPARE(fa.loadings.cols(), 2);
    MNE_VERIFY(fa.iterations >= 1 && fa.iterations <= 200);
    MNE_VERIFY((fa.noise_variance.array() > 0.0).all());
    MatrixXd model = fa.loadings * fa.loadings.transpose();
    model.diagonal() += fa.noise_variance;
    MNE_VERIFY(model.isApprox(fa.covariance, 1e-12));
    MNE_COMPARE(fa.log_likelihood, CovarianceEstimator::factorAnalysis(data, 2).second);
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testMixedSensorRegularisation()
{
    // In mV for stereo EEG, µV for the others. The last sensor is the sum of the first two in scaled units.
    const Info info = sensor_info({"seeg", "eeg", "dbs", "ecog"});
    MatrixXd data(4, 4);
    data << 1, -1, 1, -1,
        1, 1, -1, -1,
        1, -1, 1, -1,
        2, 0, 0, -2;
    VectorXd units(4);
    units << 1e-3, 1e-6, 1e-6, 1e-6;
    data = units.asDiagonal() * data;
    const MatrixXd products = units * units.transpose();

    CovarianceEstimation options;
    options.rank.kind = CovarianceRank::Kind::Info;
    options.params.diagonal_fixed = {{"eeg", 0.0}, {"seeg", 0.5}};
    options.methods = {CovarianceMethod::DiagonalFixed};
    const auto fixed = estimate_covariance(data, info, options);
    MNE_VERIFY(fixed && fixed->size() == 1);
    MatrixXd expected(4, 4);
    expected << 1.5, 0, 1, 1,
        0, 1, 0, 1,
        1, 0, 1.1, 1,
        1, 1, 1, 2.2;
    MNE_VERIFY(fixed->front().data.cwiseQuotient(products).isApprox(expected * (4.0 / 3.0), 1e-12));

    // A single channel per type has no shrinkage. Only EEG cross-terms vanish, as in MNE-Python 1.13.2.
    expected << 1, 0, 1, 1,
        0, 1, 0, 0,
        1, 0, 1, 1,
        1, 0, 1, 2;
    for (const auto method : {CovarianceMethod::LedoitWolf, CovarianceMethod::Oas}) {
        options.methods = {method};
        const auto result = estimate_covariance(data, info, options);
        MNE_VERIFY(result && result->size() == 1);
        const auto& estimate = result->front();
        MNE_VERIFY(estimate.data.cwiseQuotient(products).isApprox(expected * (4.0 / 3.0), 1e-12));
        MNE_COMPARE(estimate.shrinkage.size(), 4U);
        for (const auto& [type, coefficient] : estimate.shrinkage) {
            MNE_COMPARE(estimate.rank.at(type), 1);
            MNE_COMPARE(coefficient, 0.0);
        }
    }
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testOpticalScaling()
{
    const Info info = sensor_info({"hbr", "fnirs_od", "hbo"});
    MatrixXd data(3, 4);
    data << 1e-6, -1e-6, 1e-6, -1e-6,
        3, 3, -3, -3,
        2e-6, -2e-6, -2e-6, 2e-6;
    CovarianceEstimation options;
    options.methods = {CovarianceMethod::Shrinkage};
    options.params.shrinkage = 1.0;
    // Full shrinkage pools the three variances after scaling, then restores molar and optical density units.
    const double variance = (1.0 + 9.0 + 4.0) / 3.0 * (4.0 / 3.0);
    const auto result = estimate_covariance(data, info, options);
    MNE_VERIFY(result && result->size() == 1);
    const auto& cov = result->front().data;
    MNE_COMPARE(cov(0, 0) * 1e12, variance);
    MNE_COMPARE(cov(1, 1), variance);
    MNE_COMPARE(cov(2, 2) * 1e12, variance);
    MNE_VERIFY(cov.isDiagonal());
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testRankSelection()
{
    const Info info = sensor_info({"eeg", "eeg"});
    // Sum and difference directions with variances 2 and 8. Only the difference survives rank one.
    MatrixXd data(2, 4);
    data << 3, -3, -1, 1,
        -1, 1, 3, -3;
    data *= 1e-6;
    CovarianceEstimation options;
    options.rank.ranks["eeg"] = 1;
    const auto reduced = estimate_covariance(data, info, options);
    MNE_VERIFY(reduced && reduced->size() == 1);
    MatrixXd expected(2, 2);
    expected << 4, -4, -4, 4;
    MNE_COMPARE(reduced->front().rank.at("eeg"), 1);
    MNE_VERIFY(reduced->front().data.isApprox(expected * (4e-12 / 3.0), 1e-12));

    options.rank.ranks.clear();
    options.rank.kind = CovarianceRank::Kind::Info;
    const auto full = estimate_covariance(data, info, options);
    MNE_VERIFY(full && full->size() == 1);
    expected << 5, -3, -3, 5;
    MNE_COMPARE(full->front().rank.at("eeg"), 2);
    MNE_VERIFY(full->front().data.isApprox(expected * (4e-12 / 3.0), 1e-12));
    MNE_VERIFY(!estimate_covariance(data.leftCols(1), info, options));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testSingularFolds()
{
    // Each training fold has zero variance in the only direction present in the held-out fold.
    const Info info = sensor_info({"eeg", "eeg"});
    MatrixXd data(2, 4);
    data << 1, -1, 0, 0, 0, 0, 1, -1;
    data *= 0.5e-6;
    CovarianceEstimation options;
    options.scalings["eeg"] = 2e6;
    options.cv = 2;
    options.methods = {CovarianceMethod::Empirical, CovarianceMethod::Shrunk, CovarianceMethod::LedoitWolf, CovarianceMethod::Oas};
    options.params.shrunk = {0.0, 0.5, 1.0};
    const auto results = estimate_covariance(data, info, options);
    MNE_VERIFY(results && results->size() == 4);
    // MNE-Python 1.13.2 compute_covariance(cv=2, return_estimators=True). The final covariance is
    // isotropic for all four fits, but the two fully shrunk fits score higher. Ties retain request order.
    const CovarianceMethod order[] = {CovarianceMethod::Shrunk, CovarianceMethod::Oas, CovarianceMethod::Empirical, CovarianceMethod::LedoitWolf};
    const MatrixXd expected = MatrixXd::Identity(2, 2) * (0.5e-12 / 3.0);
    for (std::size_t i = 0; i < results->size(); ++i) {
        const auto& fit = (*results)[i];
        MNE_COMPARE(fit.method, order[i]);
        MNE_VERIFY(fit.data.isApprox(expected, 1e-12));
        MNE_VERIFY(fit.loglik.has_value());
        MNE_COMPARE(*fit.loglik, i < 2 ? -2.1447298858494 : -19.51313017068795);
        if (fit.method != CovarianceMethod::Empirical) {
            MNE_COMPARE(fit.shrinkage.size(), 1U);
            MNE_COMPARE(fit.shrinkage.front().second, i < 2 ? 1.0 : 0.0);
        }
    }
    options.cv = 1;
    MNE_VERIFY(!estimate_covariance(data, info, options));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testLowRankCandidates()
{
    const Info info = sensor_info({"eeg", "eeg"});
    // Identical folds with diagonal population covariance (1, 4) µV². The zero-component PCA model
    // pools the variances; zero-factor FA still fits the individual noise variances.
    MatrixXd data(2, 8);
    data << 1, -1, 1, -1, 1, -1, 1, -1,
        2, 2, -2, -2, 2, 2, -2, -2;
    data *= 1e-6;
    CovarianceEstimation options;
    options.cv = 2;
    options.rank.kind = CovarianceRank::Kind::Full;
    options.methods = {CovarianceMethod::Pca, CovarianceMethod::FactorAnalysis};
    options.params.pca = {0, 2, 3};
    options.params.factor_analysis = {0, 2};
    const auto results = estimate_covariance(data, info, options);
    MNE_VERIFY(results && results->size() == 2);
    const auto& fa = results->front();
    const auto& pca = results->back();
    MNE_COMPARE(fa.method, CovarianceMethod::FactorAnalysis);
    MNE_COMPARE(pca.method, CovarianceMethod::Pca);
    // Held-out Gaussian log-likelihoods verified with MNE-Python 1.13.2. Three components cannot fit.
    MNE_COMPARE(fa.scores.size(), 2U);
    MNE_COMPARE(pca.scores.size(), 3U);
    MNE_COMPARE(fa.scores[0], -3.5310242469692907);
    MNE_COMPARE(fa.scores[1], -3.5310242469692907);
    MNE_COMPARE(pca.scores[0], -3.7918498707352812);
    MNE_COMPARE(pca.scores[1], -3.5687063194210715);
    MNE_VERIFY(std::isnan(pca.scores[2]));
    MNE_COMPARE(pca.best_n_components, 2);
    MatrixXd expected(2, 2);
    expected << 1, 0, 0, 4;
    MNE_VERIFY(fa.data.isApprox(expected * (8e-12 / 7.0), 1e-10));
    // PCA uses sample variance even before the common n/(n-1) correction.
    MNE_VERIFY(pca.data.isApprox(expected * (64e-12 / 49.0), 1e-12));

    options.params.pca = {3};
    options.params.factor_analysis = {-1};
    for (const auto method : {CovarianceMethod::Pca, CovarianceMethod::FactorAnalysis}) {
        options.methods = {method};
        const auto invalid = estimate_covariance(data, info, options);
        MNE_VERIFY(!invalid && invalid.error().code == ErrorCode::InvalidArgument);
    }
}

//=============================================================================================================

void TestStatsCovarianceEstimator::cleanupTestCase()
{
}

//=============================================================================================================

MatrixXd TestStatsCovarianceEstimator::generateGaussianData(int nChannels, int nSamples, unsigned int seed) const
{
    std::mt19937 gen(seed);
    std::normal_distribution<double> dist(0.0, 1.0);

    MatrixXd data(nChannels, nSamples);
    for (int i = 0; i < nChannels; ++i)
        for (int j = 0; j < nSamples; ++j)
            data(i, j) = dist(gen);

    // Zero-mean
    data.colwise() -= data.rowwise().mean();
    return data;
}

//=============================================================================================================

MatrixXd TestStatsCovarianceEstimator::generateRankDeficientData(int nChannels, int nSamples, int rank, unsigned int seed) const
{
    std::mt19937 gen(seed);
    std::normal_distribution<double> dist(0.0, 1.0);

    // Generate low-rank data: nChannels × rank mixing matrix × rank × nSamples sources
    MatrixXd mixing(nChannels, rank);
    MatrixXd sources(rank, nSamples);

    for (int i = 0; i < nChannels; ++i)
        for (int j = 0; j < rank; ++j)
            mixing(i, j) = dist(gen);

    for (int i = 0; i < rank; ++i)
        for (int j = 0; j < nSamples; ++j)
            sources(i, j) = dist(gen);

    MatrixXd data = mixing * sources;
    data.colwise() -= data.rowwise().mean();
    return data;
}

//=============================================================================================================

MNE_TEST_MAIN(TestStatsCovarianceEstimator,
              MNE_TEST(testLedoitWolfShrinkageRange),
              MNE_TEST(testLedoitWolfPositiveDefinite),
              MNE_TEST(testLedoitWolfFullRankData),
              MNE_TEST(testLedoitWolfRankDeficient),
              MNE_TEST(testLedoitWolfConditionNumber),
              MNE_TEST(testLedoitWolfSymmetry),
              MNE_TEST(testLedoitWolfDimensions),
              MNE_TEST(testLedoitWolfIdentityLimit),
              MNE_TEST(testOasShrinkageRange),
              MNE_TEST(testOasPositiveDefinite),
              MNE_TEST(testOasSymmetry),
              MNE_TEST(testDiagFixedPositiveDefinite),
              MNE_TEST(testDiagFixedIncreasedDiagonal),
              MNE_TEST(testPcaDimensions),
              MNE_TEST(testPcaAutoRank),
              MNE_TEST(testPcaExplicitRank),
              MNE_TEST(testPcaSymmetry),
              MNE_TEST(testFactorAnalysisDimensions),
              MNE_TEST(testFactorAnalysisSymmetry),
              MNE_TEST(testFactorAnalysisPositiveDefinite),
              MNE_TEST(testAutoSelectReturnsValid),
              MNE_TEST(testAutoSelectMethodIndex),
              MNE_TEST(testAutoSelectLeaveOneOut),
              MNE_TEST(testAutoSelectInsufficientData),
              MNE_TEST(testGaussianLogLikelihoodFinite),
              MNE_TEST(testShrinkageInSensorUnits),
              MNE_TEST(testShrinkageWithoutContrast),
              MNE_TEST(testTemplatesEstimateInFloat),
              MNE_TEST(testFactorAnalysisModelParts),
              MNE_TEST(testMixedSensorRegularisation),
              MNE_TEST(testOpticalScaling),
              MNE_TEST(testRankSelection),
              MNE_TEST(testSingularFolds),
              MNE_TEST(testLowRankCandidates))
