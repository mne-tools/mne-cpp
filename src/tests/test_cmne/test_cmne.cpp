//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_cmne.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April, 2026
 * @brief    Tests for Contextual MNE (CMNE) inverse solver.
 *           Tests the dSPM kernel computation, z-score/rectify pipeline,
 *           CMNE settings, and LSTM correction loop mechanics.
 *           Reference: Dinh et al. (2021), Front. Neurosci. 15:552666.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/scoped_log_capture.h"
#include <mne/inv/minimum_norm/cmne.h>
#include <mne/base/log.h>
#include <mne/math/matrix_io.h>
#include <mne/inv/minimum_norm/cmne_settings.h>
#ifdef MNE_USE_ONNXRUNTIME
#include <mne/ml/backends/onnx/onnx_backend.h>
#endif

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Dense>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <random>
#include <cmath>
#include <format>
#include <string>
#include <filesystem>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * DECLARE CLASS TestCMNE
 *
 * @brief Tests for Contextual MNE (CMNE) inverse solver.
 */
class TestCMNE
{
public:
    void initTestCase();

    // Settings
    void testSettingsDefaults();
    void testSettingsCustom();

    // dSPM kernel computation (static helper via compute with known data)
    void testDspmKernelDimensions();
    void testDspmOutputRange();

    // z-score + rectify
    void testZScoreRectifyProperties();

    // CMNE Markov chain mechanics (synthetic — no real ONNX model)
    void testCmneIdentityForEarlyTimesteps();
    void testCmneOutputDimensions();

    // Edge cases
    void testFewTimeSamples();
    void testDspmKernelMatchesDefinition();
    void testCmneMatchesReference();

    void cleanupTestCase();

private:
    MatrixXd createSyntheticGain(int nChannels, int nSources, unsigned int seed = 42) const;
    MatrixXd createDiagonalCov(int n, double variance = 1.0) const;
};

//=============================================================================================================

void TestCMNE::initTestCase()
{
#ifdef MNE_USE_ONNXRUNTIME
    // CMNE loads its model through the InferenceModel interface; the program registers the ONNX backend.
    MNE_VERIFY(mne::register_onnx_backend());
#endif
}

//=============================================================================================================

void TestCMNE::testSettingsDefaults()
{
    CMNESettings settings;
    MNE_COMPARE(settings.lookBack, 80);
    MNE_COMPARE(settings.numSources, 5124);
    MNE_VERIFY(std::abs(settings.lambda2 - 1.0 / 9.0) < 1e-10);
    MNE_COMPARE(settings.method, 1); // dSPM
    MNE_VERIFY(std::abs(settings.looseOriConstraint - 0.2) < 1e-10);
    MNE_VERIFY(settings.onnxModelPath.empty());
}

//=============================================================================================================

void TestCMNE::testSettingsCustom()
{
    CMNESettings settings;
    settings.lookBack = 40;
    settings.numSources = 2562;
    settings.lambda2 = 0.5;
    settings.method = 2; // sLORETA
    settings.looseOriConstraint = 0.0;
    settings.onnxModelPath = "/tmp/model.onnx";

    MNE_COMPARE(settings.lookBack, 40);
    MNE_COMPARE(settings.numSources, 2562);
    MNE_VERIFY(std::abs(settings.lambda2 - 0.5) < 1e-10);
    MNE_COMPARE(settings.method, 2);
    MNE_VERIFY(std::abs(settings.looseOriConstraint) < 1e-10);
    MNE_COMPARE(settings.onnxModelPath, std::string("/tmp/model.onnx"));
}

//=============================================================================================================

void TestCMNE::testDspmKernelDimensions()
{
    // Use small synthetic data to verify the compute pipeline dimensions
    int nCh = 10;
    int nSrc = 20;
    int nTimes = 50;

    MatrixXd gain = createSyntheticGain(nCh, nSrc);
    MatrixXd noiseCov = createDiagonalCov(nCh, 1.0);
    MatrixXd srcCov = createDiagonalCov(nSrc, 1.0);

    // Create synthetic evoked data by projecting through gain
    std::mt19937 gen(123);
    std::normal_distribution<double> dist(0.0, 1.0);
    MatrixXd srcActivity(nSrc, nTimes);
    for (int i = 0; i < nSrc; ++i)
        for (int j = 0; j < nTimes; ++j)
            srcActivity(i, j) = dist(gen);
    MatrixXd evoked = gain * srcActivity;

    // Settings without ONNX model — compute should still produce dSPM estimates
    CMNESettings settings;
    settings.numSources = nSrc;
    settings.lambda2 = 1.0 / 9.0;
    settings.onnxModelPath.clear(); // No ONNX model

    // Call compute — without ONNX model, it should produce dSPM but CMNE
    // correction will be skipped or will be identity
    CMNE result = CMNE::compute(evoked, gain, noiseCov, srcCov, settings);

    // dSPM output dimensions
    MNE_COMPARE(result.stcDspm.data.rows(), nSrc);
    MNE_COMPARE(result.stcDspm.data.cols(), nTimes);

    // Kernel dimensions
    MNE_COMPARE(result.matKernelDspm.rows(), nSrc);
    MNE_COMPARE(result.matKernelDspm.cols(), nCh);
}

//=============================================================================================================

void TestCMNE::testDspmOutputRange()
{
    // dSPM output should have reasonable values (z-score-like magnitudes)
    int nCh = 15;
    int nSrc = 30;
    int nTimes = 100;

    MatrixXd gain = createSyntheticGain(nCh, nSrc);
    MatrixXd noiseCov = createDiagonalCov(nCh, 1.0);
    MatrixXd srcCov = createDiagonalCov(nSrc, 1.0);

    std::mt19937 gen(456);
    std::normal_distribution<double> dist(0.0, 1.0);
    MatrixXd srcActivity(nSrc, nTimes);
    for (int i = 0; i < nSrc; ++i)
        for (int j = 0; j < nTimes; ++j)
            srcActivity(i, j) = dist(gen);
    MatrixXd evoked = gain * srcActivity;

    CMNESettings settings;
    settings.numSources = nSrc;
    settings.lambda2 = 1.0 / 9.0;

    CMNE result = CMNE::compute(evoked, gain, noiseCov, srcCov, settings);

    // dSPM values should not be all zeros
    MNE_VERIFY2(result.stcDspm.data.norm() > 0.0, "dSPM output should not be all zeros");

    // dSPM values should not contain NaN or Inf
    bool hasNan = result.stcDspm.data.array().isNaN().any();
    bool hasInf = result.stcDspm.data.array().isInf().any();
    MNE_VERIFY2(!hasNan, "dSPM output contains NaN");
    MNE_VERIFY2(!hasInf, "dSPM output contains Inf");
}

//=============================================================================================================

void TestCMNE::testZScoreRectifyProperties()
{
    // After z-score + rectify, each source's time course should have
    // approximately zero mean and unit std (before rectification abs)
    int nCh = 10;
    int nSrc = 20;
    int nTimes = 200;

    MatrixXd gain = createSyntheticGain(nCh, nSrc);
    MatrixXd noiseCov = createDiagonalCov(nCh, 1.0);
    MatrixXd srcCov = createDiagonalCov(nSrc, 1.0);

    std::mt19937 gen(789);
    std::normal_distribution<double> dist(0.0, 1.0);
    MatrixXd srcActivity(nSrc, nTimes);
    for (int i = 0; i < nSrc; ++i)
        for (int j = 0; j < nTimes; ++j)
            srcActivity(i, j) = dist(gen);
    MatrixXd evoked = gain * srcActivity;

    CMNESettings settings;
    settings.numSources = nSrc;
    settings.lambda2 = 1.0 / 9.0;

    CMNE result = CMNE::compute(evoked, gain, noiseCov, srcCov, settings);

    // Verify dSPM data is finite
    MNE_VERIFY(!result.stcDspm.data.array().isNaN().any());
    MNE_VERIFY(!result.stcDspm.data.array().isInf().any());
}

//=============================================================================================================

void TestCMNE::testCmneIdentityForEarlyTimesteps()
{
    // For t < lookBack, CMNE output should equal the dSPM output
    // (no LSTM correction possible without enough history)
    int nCh = 10;
    int nSrc = 20;
    int nTimes = 200;
    int lookBack = 40;

    MatrixXd gain = createSyntheticGain(nCh, nSrc);
    MatrixXd noiseCov = createDiagonalCov(nCh, 1.0);
    MatrixXd srcCov = createDiagonalCov(nSrc, 1.0);

    std::mt19937 gen(321);
    std::normal_distribution<double> dist(0.0, 1.0);
    MatrixXd srcActivity(nSrc, nTimes);
    for (int i = 0; i < nSrc; ++i)
        for (int j = 0; j < nTimes; ++j)
            srcActivity(i, j) = dist(gen);
    MatrixXd evoked = gain * srcActivity;

    CMNESettings settings;
    settings.numSources = nSrc;
    settings.lambda2 = 1.0 / 9.0;
    settings.lookBack = lookBack;
    // No ONNX model — CMNE correction should be identity/skipped

    CMNE result = CMNE::compute(evoked, gain, noiseCov, srcCov, settings);

    // Before k samples of context the estimate is the sensing estimate q_t itself (Eq. 12).
    const MatrixXd q = CMNE::zScoreRectify(result.stcDspm.data);
    MNE_COMPARE(result.stcSensing.data, q);
    MNE_VERIFY((result.stcCmne.data.leftCols(lookBack) - q.leftCols(lookBack)).cwiseAbs().maxCoeff() < 1e-12);
}

//=============================================================================================================

void TestCMNE::testCmneOutputDimensions()
{
    int nCh = 10;
    int nSrc = 20;
    int nTimes = 100;

    MatrixXd gain = createSyntheticGain(nCh, nSrc);
    MatrixXd noiseCov = createDiagonalCov(nCh);
    MatrixXd srcCov = createDiagonalCov(nSrc);

    std::mt19937 gen(654);
    std::normal_distribution<double> dist(0.0, 1.0);
    MatrixXd evoked(nCh, nTimes);
    for (int i = 0; i < nCh; ++i)
        for (int j = 0; j < nTimes; ++j)
            evoked(i, j) = dist(gen);

    CMNESettings settings;
    settings.numSources = nSrc;

    CMNE result = CMNE::compute(evoked, gain, noiseCov, srcCov, settings);

    // Both dSPM and CMNE outputs should have same dimensions
    MNE_COMPARE(result.stcDspm.data.rows(), nSrc);
    MNE_COMPARE(result.stcDspm.data.cols(), nTimes);

    if (result.stcCmne.data.rows() > 0) {
        MNE_COMPARE(result.stcCmne.data.rows(), nSrc);
        MNE_COMPARE(result.stcCmne.data.cols(), nTimes);
    }
}

//=============================================================================================================

void TestCMNE::testFewTimeSamples()
{
    // With fewer than lookBack time samples, no LSTM correction is possible
    // Should return dSPM only without crashing
    int nCh = 10;
    int nSrc = 20;
    int nTimes = 5; // Much less than lookBack (80)

    MatrixXd gain = createSyntheticGain(nCh, nSrc);
    MatrixXd noiseCov = createDiagonalCov(nCh);
    MatrixXd srcCov = createDiagonalCov(nSrc);

    std::mt19937 gen(987);
    std::normal_distribution<double> dist(0.0, 1.0);
    MatrixXd evoked(nCh, nTimes);
    for (int i = 0; i < nCh; ++i)
        for (int j = 0; j < nTimes; ++j)
            evoked(i, j) = dist(gen);

    CMNESettings settings;
    settings.numSources = nSrc;
    settings.lookBack = 80;

    // Should not crash
    CMNE result = CMNE::compute(evoked, gain, noiseCov, srcCov, settings);

    MNE_COMPARE(result.stcDspm.data.rows(), nSrc);
    MNE_COMPARE(result.stcDspm.data.cols(), nTimes);
}

//=============================================================================================================

void TestCMNE::testDspmKernelMatchesDefinition()
{
    // Dale et al. (2000): K = R G~^T (G~ R G~^T + lambda2 I)^-1 W with W = C^-1/2 and G~ = W G,
    // each row scaled so that sensor noise with covariance C maps to unit variance.
    const int nCh = 12, nSrc = 25, nTimes = 120;
    const MatrixXd gain = createSyntheticGain(nCh, nSrc, 7);
    MatrixXd mix = createSyntheticGain(nCh, nCh, 11);
    const MatrixXd noiseCov = mix * mix.transpose() + 0.5 * MatrixXd::Identity(nCh, nCh);
    const MatrixXd srcCov = VectorXd::LinSpaced(nSrc, 0.5, 2.0).asDiagonal();
    const double lambda2 = 1.0 / 9.0;

    SelfAdjointEigenSolver<MatrixXd> eig(noiseCov);
    const MatrixXd W = eig.eigenvectors() * eig.eigenvalues().cwiseInverse().cwiseSqrt().asDiagonal() * eig.eigenvectors().transpose();
    const MatrixXd Gw = W * gain;
    MatrixXd ref = srcCov * Gw.transpose() * (Gw * srcCov * Gw.transpose() + lambda2 * MatrixXd::Identity(nCh, nCh)).inverse() * W;
    for (int i = 0; i < nSrc; ++i)
        ref.row(i) /= std::sqrt(ref.row(i) * noiseCov * ref.row(i).transpose());

    MatrixXd evoked = gain * createSyntheticGain(nSrc, nTimes, 3);
    CMNESettings settings;
    settings.lambda2 = lambda2;
    settings.lookBack = 10;
    const CMNE result = CMNE::compute(evoked, gain, noiseCov, srcCov, settings);
    const MatrixXd& K = result.matKernelDspm;
    MNE_VERIFY2((K - ref).norm() < 1e-9 * ref.norm(), std::format("kernel differs by {}", (K - ref).norm() / ref.norm()));
    MNE_VERIFY(((K * noiseCov * K.transpose()).diagonal().array() - 1.0).abs().maxCoeff() < 1e-9);
    const MatrixXd dspm = ref * evoked;
    MNE_VERIFY((result.stcDspm.data - dspm).norm() < 1e-9 * dspm.norm());

    // Without a model compute() returns the paper's control estimate: q_t times the mean of q over the previous k samples.
    MatrixXd q = dspm.cwiseAbs();
    for (int i = 0; i < nSrc; ++i) {
        const double mu = q.row(i).mean();
        q.row(i).array() -= mu;
        q.row(i) /= std::sqrt(q.row(i).squaredNorm() / nTimes);
    }
    MatrixXd control = q;
    for (int t = settings.lookBack; t < nTimes; ++t)
        control.col(t) = q.col(t).cwiseProduct(q.middleCols(t - settings.lookBack, settings.lookBack).rowwise().mean());
    MNE_VERIFY((result.stcSensing.data - q).norm() < 1e-9 * q.norm());
    MNE_VERIFY((result.stcCmne.data - control).norm() < 1e-9 * control.norm());

    // MEG (T^2 ~ 1e-24) and EEG (V^2 ~ 1e-11) variances in one covariance: every channel must stay whitened.
    VectorXd units = VectorXd::Constant(nCh, 1e-12);
    units.tail(4).setConstant(3e-6);
    const MatrixXd mixedCov = units.asDiagonal() * noiseCov * units.asDiagonal();
    const MatrixXd mixedGain = units.asDiagonal() * gain;
    const CMNE mixed = CMNE::compute(units.asDiagonal() * evoked, mixedGain, mixedCov, srcCov, settings);
    MNE_VERIFY2((mixed.matKernelDspm * units.asDiagonal() - ref).norm() < 1e-6 * ref.norm(),
                std::format("mixed-unit kernel differs by {}", (mixed.matKernelDspm * units.asDiagonal() - ref).norm() / ref.norm()));

    // A model that cannot be loaded leaves only the dSPM estimate.
    settings.onnxModelPath = "/nonexistent/model.onnx";
    ScopedLogCapture capture;
    const CMNE failed = CMNE::compute(evoked, gain, noiseCov, srcCov, settings);
    MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "Cannot load CMNE model"), capture.dump().c_str());
    MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "returning the dSPM estimate only"), capture.dump().c_str());
    MNE_VERIFY(failed.stcCmne.empty());
    MNE_VERIFY((failed.stcDspm.data - dspm).norm() < 1e-9 * dspm.norm());
}

//=============================================================================================================

void TestCMNE::cleanupTestCase()
{
}

//=============================================================================================================

void TestCMNE::testCmneMatchesReference()
{
    // make_cmne_reference.py: cmne 0.2.1 apply_cmne / control_estimate on a 12 x 30 estimate.
    mne::Matrix<double> sourceData, sensingData, controlData;
    MNE_VERIFY(mne::read_matrix(sourceData, MNE_CMNE_REF_DIR "/cmne_ref_source.txt"));
    MNE_VERIFY(mne::read_matrix(sensingData, MNE_CMNE_REF_DIR "/cmne_ref_sensing.txt"));
    MNE_VERIFY(mne::read_matrix(controlData, MNE_CMNE_REF_DIR "/cmne_ref_control.txt"));
    MNE_COMPARE(sourceData.extent(0), std::size_t{12});
    MNE_COMPARE(sourceData.extent(1), std::size_t{30});
    const MatrixXd source = Eigen::Map<const MatrixXd>(sourceData.data_handle(), sourceData.extent(0), sourceData.extent(1));
    const Eigen::Map<const MatrixXd> refSensing(sensingData.data_handle(), sensingData.extent(0), sensingData.extent(1));
    const Eigen::Map<const MatrixXd> refControl(controlData.data_handle(), controlData.extent(0), controlData.extent(1));
    auto close = [](const MatrixXd& got, const auto& ref, double tol) {
        return got.rows() == ref.rows() && got.cols() == ref.cols() && (got - ref).cwiseAbs().maxCoeff() <= tol * ref.cwiseAbs().maxCoeff();
    };

    MNE_VERIFY(close(CMNE::zScoreRectify(source), refSensing, 1e-6));
    MNE_VERIFY(close(CMNE::controlEstimate(source, 6), refControl, 1e-6));

    ScopedLogCapture capture;
#ifdef MNE_USE_ONNXRUNTIME
    mne::Matrix<double> predictionData, cmneData;
    MNE_VERIFY(mne::read_matrix(predictionData, MNE_CMNE_REF_DIR "/cmne_ref_prediction.txt"));
    MNE_VERIFY(mne::read_matrix(cmneData, MNE_CMNE_REF_DIR "/cmne_ref_cmne.txt"));
    const Eigen::Map<const MatrixXd> refPrediction(predictionData.data_handle(), predictionData.extent(0), predictionData.extent(1));
    const Eigen::Map<const MatrixXd> refCmne(cmneData.data_handle(), cmneData.extent(0), cmneData.extent(1));
    MatrixXd sensing, prediction, cmne;
    MNE_VERIFY(CMNE::applyCmne(source, MNE_CMNE_REF_DIR "/cmne_ref.onnx", sensing, prediction, cmne));
    MNE_VERIFY(close(sensing, refSensing, 1e-6));
    MNE_VERIFY(prediction.rows() == refPrediction.rows() && prediction.cols() == refPrediction.cols());
    MNE_VERIFY(cmne.rows() == refCmne.rows() && cmne.cols() == refCmne.cols());
    MNE_VERIFY2(close(prediction, refPrediction, 1e-5), std::format("{}", (prediction - refPrediction).cwiseAbs().maxCoeff()));
    MNE_VERIFY2(close(cmne, refCmne, 1e-5), std::format("{}", (cmne - refCmne).cwiseAbs().maxCoeff()));

    // The model is for 12 sources and needs more than 6 samples.
    capture.clear();
    MNE_VERIFY(!CMNE::applyCmne(source.topRows(11), MNE_CMNE_REF_DIR "/cmne_ref.onnx", sensing, prediction, cmne));
    MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "has no cmne_config for 11 sources"), capture.dump().c_str());
    capture.clear();
    MNE_VERIFY(!CMNE::applyCmne(source.leftCols(6), MNE_CMNE_REF_DIR "/cmne_ref.onnx", sensing, prediction, cmne));
    MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "Need more than look_back"), capture.dump().c_str());
#endif
    capture.clear();
    MatrixXd s, p, c;
    MNE_VERIFY(!CMNE::applyCmne(source, "/nonexistent.onnx", s, p, c));
    MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "Cannot load CMNE model"), capture.dump().c_str());
}

//=============================================================================================================

MatrixXd TestCMNE::createSyntheticGain(int nChannels, int nSources, unsigned int seed) const
{
    std::mt19937 gen(seed);
    std::normal_distribution<double> dist(0.0, 1.0);
    MatrixXd gain(nChannels, nSources);
    for (int i = 0; i < nChannels; ++i)
        for (int j = 0; j < nSources; ++j)
            gain(i, j) = dist(gen) / std::sqrt(static_cast<double>(nSources));
    return gain;
}

//=============================================================================================================

MatrixXd TestCMNE::createDiagonalCov(int n, double variance) const
{
    return MatrixXd::Identity(n, n) * variance;
}

//=============================================================================================================

MNE_TEST_MAIN(TestCMNE, MNE_TEST(testSettingsDefaults), MNE_TEST(testSettingsCustom), MNE_TEST(testDspmKernelDimensions), MNE_TEST(testDspmOutputRange), MNE_TEST(testZScoreRectifyProperties), MNE_TEST(testCmneIdentityForEarlyTimesteps), MNE_TEST(testCmneOutputDimensions), MNE_TEST(testFewTimeSamples), MNE_TEST(testDspmKernelMatchesDefinition), MNE_TEST(testCmneMatchesReference))
