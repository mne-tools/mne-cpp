//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_stats_covariance_estimator.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April, 2026
 * @brief    Tests for Ledoit-Wolf shrinkage covariance estimator.
 *           Uses synthetic data with known covariance structure.
 *           Reference: Ledoit & Wolf (2004), "A well-conditioned estimator for
 *           large-dimensional covariance matrices".
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/stats/covariance_estimator.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QObject>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Cholesky>
#include <Eigen/Eigenvalues>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <random>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * DECLARE CLASS TestStatsCovarianceEstimator
 *
 * @brief Tests for Ledoit-Wolf shrinkage covariance estimator.
 */
class TestStatsCovarianceEstimator : public QObject
{
    Q_OBJECT

private slots:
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

    // Log-likelihood tests
    void testGaussianLogLikelihoodFinite();

    // Templates
    void testTemplatesEstimateInFloat();
    void testFactorAnalysisModelParts();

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
    QVERIFY2(alpha >= 0.0 && alpha <= 1.0,
             qPrintable(QString("Shrinkage alpha=%1, expected [0,1]").arg(alpha)));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testLedoitWolfPositiveDefinite()
{
    // Result must be positive definite (all eigenvalues > 0)
    MatrixXd data = generateGaussianData(30, 200);
    auto [cov, alpha] = CovarianceEstimator::ledoitWolf(data);

    SelfAdjointEigenSolver<MatrixXd> solver(cov);
    double minEig = solver.eigenvalues().minCoeff();
    QVERIFY2(minEig > 0.0,
             qPrintable(QString("Min eigenvalue=%1, expected > 0").arg(minEig)));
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

    QVERIFY2(alpha < 0.3,
             qPrintable(QString("For Toeplitz-structured data, alpha=%1 should be small").arg(alpha)));

    // Output covariance should closely match the true structure
    double maxDiff = (cov - trueCov).cwiseAbs().maxCoeff();
    QVERIFY2(maxDiff < 0.5,
             qPrintable(QString("Estimated cov should match Toeplitz, maxDiff=%1").arg(maxDiff)));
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
    QVERIFY2(minEig > 0.0,
             qPrintable(QString("Rank-deficient: min eigenvalue=%1, expected > 0").arg(minEig)));

    // Alpha should be substantial for rank-deficient data
    QVERIFY2(alpha > 0.1,
             qPrintable(QString("Rank-deficient data should have alpha > 0.1, got %1").arg(alpha)));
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

    QVERIFY2(condNum < 1e6,
             qPrintable(QString("Condition number=%1, expected < 1e6").arg(condNum)));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testLedoitWolfSymmetry()
{
    // Output covariance must be symmetric
    MatrixXd data = generateGaussianData(20, 100);
    auto [cov, alpha] = CovarianceEstimator::ledoitWolf(data);

    double asymmetry = (cov - cov.transpose()).norm();
    QVERIFY2(asymmetry < 1e-12,
             qPrintable(QString("Asymmetry norm=%1, expected ~0").arg(asymmetry)));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testLedoitWolfDimensions()
{
    // Output dimensions must match n_channels × n_channels
    int nCh = 25;
    MatrixXd data = generateGaussianData(nCh, 200);
    auto [cov, alpha] = CovarianceEstimator::ledoitWolf(data);

    QCOMPARE(cov.rows(), nCh);
    QCOMPARE(cov.cols(), nCh);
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
        QVERIFY2(std::abs(cov(i, i) - 1.0) < 0.1,
                 qPrintable(QString("Diagonal(%1)=%2, expected ~1.0").arg(i).arg(cov(i, i))));
    }
}

//=============================================================================================================
// OAS tests
//=============================================================================================================

void TestStatsCovarianceEstimator::testOasShrinkageRange()
{
    MatrixXd data = generateGaussianData(20, 100);
    auto [cov, rho] = CovarianceEstimator::oas(data);
    QVERIFY2(rho >= 0.0 && rho <= 1.0,
             qPrintable(QString("OAS rho=%1, expected [0,1]").arg(rho)));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testOasPositiveDefinite()
{
    MatrixXd data = generateGaussianData(30, 200);
    auto [cov, rho] = CovarianceEstimator::oas(data);

    SelfAdjointEigenSolver<MatrixXd> solver(cov);
    double minEig = solver.eigenvalues().minCoeff();
    QVERIFY2(minEig > 0.0,
             qPrintable(QString("OAS min eigenvalue=%1, expected > 0").arg(minEig)));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testOasSymmetry()
{
    MatrixXd data = generateGaussianData(20, 100);
    auto [cov, rho] = CovarianceEstimator::oas(data);
    double asymmetry = (cov - cov.transpose()).norm();
    QVERIFY2(asymmetry < 1e-12,
             qPrintable(QString("OAS asymmetry=%1").arg(asymmetry)));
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
    QVERIFY2(minEig > 0.0,
             qPrintable(QString("DiagFixed min eigenvalue=%1").arg(minEig)));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testDiagFixedIncreasedDiagonal()
{
    MatrixXd data = generateGaussianData(10, 200);
    auto [covBase, reg0] = CovarianceEstimator::diagonalFixed(data, 0.0);
    auto [covReg, reg1] = CovarianceEstimator::diagonalFixed(data, 0.2);

    // Diagonal elements should be larger with regularisation
    for (int i = 0; i < 10; ++i) {
        QVERIFY2(covReg(i, i) >= covBase(i, i),
                 qPrintable(QString("DiagFixed: reg diagonal(%1)=%2 < base=%3")
                                .arg(i)
                                .arg(covReg(i, i))
                                .arg(covBase(i, i))));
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
    QCOMPARE(cov.rows(), nCh);
    QCOMPARE(cov.cols(), nCh);
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testPcaAutoRank()
{
    // Rank-deficient data → PCA auto-rank should detect the true rank
    int nCh = 30;
    int trueRank = 10;
    MatrixXd data = generateRankDeficientData(nCh, 200, trueRank);
    auto [cov, detectedRank] = CovarianceEstimator::pca(data);

    QVERIFY2(static_cast<int>(detectedRank) <= trueRank + 2,
             qPrintable(QString("PCA auto rank=%1, true rank=%2")
                            .arg(detectedRank)
                            .arg(trueRank)));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testPcaExplicitRank()
{
    int nCh = 20;
    int explicitRank = 5;
    MatrixXd data = generateGaussianData(nCh, 200);
    auto [cov, rank] = CovarianceEstimator::pca(data, explicitRank);

    QCOMPARE(static_cast<int>(rank), explicitRank);

    // Check that the effective rank is <= explicitRank
    SelfAdjointEigenSolver<MatrixXd> solver(cov);
    int nonZero = 0;
    double maxEig = solver.eigenvalues().maxCoeff();
    for (int i = 0; i < nCh; ++i) {
        if (solver.eigenvalues()(i) > maxEig * 1e-10)
            ++nonZero;
    }
    QCOMPARE(nonZero, explicitRank);
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testPcaSymmetry()
{
    MatrixXd data = generateGaussianData(15, 100);
    auto [cov, rank] = CovarianceEstimator::pca(data);
    double asymmetry = (cov - cov.transpose()).norm();
    QVERIFY2(asymmetry < 1e-12,
             qPrintable(QString("PCA asymmetry=%1").arg(asymmetry)));
}

//=============================================================================================================
// Factor Analysis tests
//=============================================================================================================

void TestStatsCovarianceEstimator::testFactorAnalysisDimensions()
{
    int nCh = 15;
    MatrixXd data = generateGaussianData(nCh, 300);
    auto [cov, ll] = CovarianceEstimator::factorAnalysis(data, 3);
    QCOMPARE(cov.rows(), nCh);
    QCOMPARE(cov.cols(), nCh);
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testFactorAnalysisSymmetry()
{
    MatrixXd data = generateGaussianData(10, 200);
    auto [cov, ll] = CovarianceEstimator::factorAnalysis(data, 3);
    double asymmetry = (cov - cov.transpose()).norm();
    QVERIFY2(asymmetry < 1e-12,
             qPrintable(QString("FA asymmetry=%1").arg(asymmetry)));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testFactorAnalysisPositiveDefinite()
{
    MatrixXd data = generateGaussianData(15, 300);
    auto [cov, ll] = CovarianceEstimator::factorAnalysis(data, 3);

    SelfAdjointEigenSolver<MatrixXd> solver(cov);
    double minEig = solver.eigenvalues().minCoeff();
    QVERIFY2(minEig > 0.0,
             qPrintable(QString("FA min eigenvalue=%1").arg(minEig)));
}

//=============================================================================================================
// Auto-select tests
//=============================================================================================================

void TestStatsCovarianceEstimator::testAutoSelectReturnsValid()
{
    MatrixXd data = generateGaussianData(10, 200);
    auto [cov, bestMethod] = CovarianceEstimator::autoSelect(data, 3);

    // Must be positive semi-definite and symmetric
    QCOMPARE(cov.rows(), static_cast<Eigen::Index>(10));
    QCOMPARE(cov.cols(), static_cast<Eigen::Index>(10));
    double asymmetry = (cov - cov.transpose()).norm();
    QVERIFY2(asymmetry < 1e-10,
             qPrintable(QString("Auto-select asymmetry=%1").arg(asymmetry)));
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testAutoSelectMethodIndex()
{
    MatrixXd data = generateGaussianData(10, 200);
    auto [cov, bestMethod] = CovarianceEstimator::autoSelect(data, 3);

    int method = static_cast<int>(bestMethod);
    QVERIFY2(method >= 0 && method <= 5,
             qPrintable(QString("Auto-select method=%1, expected [0,5]").arg(method)));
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
    QVERIFY2(std::isfinite(ll),
             qPrintable(QString("Log-likelihood=%1, expected finite").arg(ll)));
    QVERIFY2(ll < 0.0,
             qPrintable(QString("Log-likelihood=%1, expected negative").arg(ll)));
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

    QVERIFY((lw.covariance.cast<double>() - lwRef).norm() < 1e-4 * lwRef.norm());
    QVERIFY(std::abs(lw.shrinkage - alphaRef) < 1e-4);
    QVERIFY((oas.covariance.cast<double>() - oasRef).norm() < 1e-4 * oasRef.norm());
    QVERIFY(std::abs(oas.shrinkage - rhoRef) < 1e-4);
    QVERIFY((fa.covariance.cast<double>() - faRef).norm() < 1e-3 * faRef.norm());
}

//=============================================================================================================

void TestStatsCovarianceEstimator::testFactorAnalysisModelParts()
{
    const MatrixXd data = generateGaussianData(8, 400);
    const FactorAnalysisCovariance<double> fa = factor_analysis_covariance(data, 2);

    QCOMPARE(fa.loadings.rows(), 8);
    QCOMPARE(fa.loadings.cols(), 2);
    QVERIFY(fa.iterations >= 1 && fa.iterations <= 200);
    QVERIFY((fa.noise_variance.array() > 0.0).all());
    MatrixXd model = fa.loadings * fa.loadings.transpose();
    model.diagonal() += fa.noise_variance;
    QVERIFY(model.isApprox(fa.covariance, 1e-12));
    QCOMPARE(fa.log_likelihood, CovarianceEstimator::factorAnalysis(data, 2).second);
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

QTEST_GUILESS_MAIN(TestStatsCovarianceEstimator)
#include "test_stats_covariance_estimator.moc"
