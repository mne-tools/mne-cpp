//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_bad_channel_detector.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March, 2026
 * @brief    Unit tests for BadChannelDetector.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/dsp/artifacts/bad_channel_detector.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <numbers>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// HELPERS
//=============================================================================================================

namespace
{

/** Build an n_ch × n_samp matrix where all channels are correlated sinusoids. */
MatrixXd makeSineMatrix(int nCh, int nSamp, double sFreq, double freqHz)
{
    MatrixXd m(nCh, nSamp);
    for (int ch = 0; ch < nCh; ++ch) {
        double phase = ch * 0.1; // small phase offset so channels are distinct but correlated
        for (int t = 0; t < nSamp; ++t)
            m(ch, t) = std::sin(2.0 * std::numbers::pi * freqHz * t / sFreq + phase);
    }
    return m;
}

} // anonymous namespace

//=============================================================================================================

class TestDspBadChannelDetector : public QObject
{
    Q_OBJECT

private slots:
    // ---- detectFlat ----
    void detectFlat_identifiesZeroChannel();
    void detectFlat_identifiesSubThresholdChannel();
    void detectFlat_leavesNormalChannelUnflagged();
    void detectFlat_allFlatReturnsAllIndices();

    // ---- detectHighVariance ----
    void detectHighVariance_identifiesNoisyChannel();
    void detectHighVariance_leavesNormalChannelsUnflagged();
    void detectHighVariance_tooFewChannels_returnsEmpty();

    // ---- detectLowCorrelation ----
    void detectLowCorrelation_identifiesUncorrelatedChannel();
    void detectLowCorrelation_correlatedChannels_unflagged();
    void detectLowCorrelation_singleChannel_returnsEmpty();

    // ---- detect (combined) ----
    void detect_unionOfAllThree();
    void detect_noDefaults_clean_returnsEmpty();
};

//=============================================================================================================
// detectFlat tests
//=============================================================================================================

void TestDspBadChannelDetector::detectFlat_identifiesZeroChannel()
{
    const int nCh = 5, nSamp = 1000;
    MatrixXd data = makeSineMatrix(nCh, nSamp, 1000.0, 10.0);
    // Set channel 2 to zero (flat)
    data.row(2).setZero();

    auto bad = BadChannelDetector::detectFlat(data, 1e-10);
    QVERIFY(std::ranges::contains(bad, 2));
    QVERIFY(!std::ranges::contains(bad, 0));
}

//=============================================================================================================

void TestDspBadChannelDetector::detectFlat_identifiesSubThresholdChannel()
{
    const int nCh = 4, nSamp = 500;
    MatrixXd data = MatrixXd::Ones(nCh, nSamp);
    // Channel 1 has PTP = 1e-15 < threshold 1e-13
    data.row(1) = RowVectorXd::Constant(nSamp, 0.0) + RowVectorXd::LinSpaced(nSamp, 0.0, 1e-15);

    auto bad = BadChannelDetector::detectFlat(data, 1e-13);
    QVERIFY(std::ranges::contains(bad, 1));
}

//=============================================================================================================

void TestDspBadChannelDetector::detectFlat_leavesNormalChannelUnflagged()
{
    const int nCh = 3, nSamp = 500;
    MatrixXd data = makeSineMatrix(nCh, nSamp, 1000.0, 20.0);

    auto bad = BadChannelDetector::detectFlat(data, 1e-13);
    QVERIFY(bad.empty());
}

//=============================================================================================================

void TestDspBadChannelDetector::detectFlat_allFlatReturnsAllIndices()
{
    MatrixXd data = MatrixXd::Zero(4, 200);
    auto bad = BadChannelDetector::detectFlat(data, 1e-13);
    QCOMPARE(bad.size(), 4);
}

//=============================================================================================================
// detectHighVariance tests
//=============================================================================================================

void TestDspBadChannelDetector::detectHighVariance_identifiesNoisyChannel()
{
    const int nCh = 20, nSamp = 2000;
    // All channels: small sine (amplitude ~1e-12, representing fT)
    MatrixXd data(nCh, nSamp);
    for (int ch = 0; ch < nCh; ++ch)
        for (int t = 0; t < nSamp; ++t)
            data(ch, t) = 1e-12 * std::sin(2.0 * std::numbers::pi * 10.0 * t / 1000.0);

    // Channel 5: large noise (1000x higher amplitude)
    for (int t = 0; t < nSamp; ++t)
        data(5, t) = 1e-9 * std::sin(2.0 * std::numbers::pi * 50.0 * t / 1000.0 + 0.7);

    auto bad = BadChannelDetector::detectHighVariance(data, 4.0);
    QVERIFY(std::ranges::contains(bad, 5));
}

//=============================================================================================================

void TestDspBadChannelDetector::detectHighVariance_leavesNormalChannelsUnflagged()
{
    const int nCh = 10, nSamp = 1000;
    // All channels identical amplitude sine
    MatrixXd data = makeSineMatrix(nCh, nSamp, 1000.0, 10.0);

    auto bad = BadChannelDetector::detectHighVariance(data, 4.0);
    QVERIFY(bad.empty());
}

//=============================================================================================================

void TestDspBadChannelDetector::detectHighVariance_tooFewChannels_returnsEmpty()
{
    MatrixXd data = MatrixXd::Random(2, 500);
    auto bad = BadChannelDetector::detectHighVariance(data, 4.0);
    QVERIFY(bad.empty());
}

//=============================================================================================================
// detectLowCorrelation tests
//=============================================================================================================

void TestDspBadChannelDetector::detectLowCorrelation_identifiesUncorrelatedChannel()
{
    const int nCh = 10, nSamp = 2000;
    // All channels: correlated (same 10 Hz sine with small phase offsets)
    MatrixXd data = makeSineMatrix(nCh, nSamp, 1000.0, 10.0);

    // Channel 4: replace with uncorrelated white noise
    srand(42);
    for (int t = 0; t < nSamp; ++t)
        data(4, t) = static_cast<double>(rand()) / RAND_MAX - 0.5;

    auto bad = BadChannelDetector::detectLowCorrelation(data, 0.4, 3);
    QVERIFY(std::ranges::contains(bad, 4));
}

//=============================================================================================================

void TestDspBadChannelDetector::detectLowCorrelation_correlatedChannels_unflagged()
{
    const int nCh = 8, nSamp = 2000;
    MatrixXd data = makeSineMatrix(nCh, nSamp, 1000.0, 10.0);

    auto bad = BadChannelDetector::detectLowCorrelation(data, 0.4, 3);
    QVERIFY(bad.empty());
}

//=============================================================================================================

void TestDspBadChannelDetector::detectLowCorrelation_singleChannel_returnsEmpty()
{
    MatrixXd data = MatrixXd::Random(1, 500);
    auto bad = BadChannelDetector::detectLowCorrelation(data, 0.4, 3);
    QVERIFY(bad.empty());
}

//=============================================================================================================
// Combined detect() tests
//=============================================================================================================

void TestDspBadChannelDetector::detect_unionOfAllThree()
{
    const int nCh = 12, nSamp = 2000;
    MatrixXd data = makeSineMatrix(nCh, nSamp, 1000.0, 10.0);

    // Channel 0: flat
    data.row(0).setZero();
    // Channel 6: high variance (noisy)
    for (int t = 0; t < nSamp; ++t)
        data(6, t) = 1e3 * (static_cast<double>(rand()) / RAND_MAX - 0.5);

    BadChannelDetector::Params p;
    p.dFlatThreshold = 1e-10;
    p.dVarZThresh = 4.0;
    p.dCorrThresh = 0.4;
    p.iNeighbours = 3;

    auto bad = BadChannelDetector::detect(data, p);

    // Both flagged channels must appear exactly once
    QVERIFY(std::ranges::contains(bad, 0));
    QVERIFY(std::ranges::contains(bad, 6));

    // No duplicates
    std::vector<int> sorted = bad;
    std::sort(sorted.begin(), sorted.end());
    auto it = std::unique(sorted.begin(), sorted.end());
    QCOMPARE(it, sorted.end());
}

//=============================================================================================================

void TestDspBadChannelDetector::detect_noDefaults_clean_returnsEmpty()
{
    // Completely clean data — all channels correlated, moderate amplitude
    const int nCh = 8, nSamp = 2000;
    MatrixXd data = makeSineMatrix(nCh, nSamp, 1000.0, 10.0);

    BadChannelDetector::Params p;
    p.dFlatThreshold = 1e-13;
    p.dVarZThresh = 4.0;
    p.dCorrThresh = 0.4;

    auto bad = BadChannelDetector::detect(data, p);
    QVERIFY(bad.empty());
}

//=============================================================================================================

QTEST_MAIN(TestDspBadChannelDetector)
#include "test_dsp_bad_channel_detector.moc"
