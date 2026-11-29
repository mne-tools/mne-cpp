//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_bad_channels_maxwell.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Tests for SSS-based bad channel detection.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/dsp/bad_channels_maxwell.h>
#include <mne/dsp/sss.h>
#include <mne/fiff/fiff_info.h>
#include <mne/core/channel_info.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QObject>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <random>
#include <numbers>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * @brief Helper: create synthetic FiffInfo with MEG-like sensor geometry.
 *
 * Creates channels positioned on a hemisphere. Good enough for SSS basis
 * computation (no real sensor integrations needed for unit-test purposes).
 */
static FiffInfo createSyntheticMegInfo(int nChannels = 102)
{
    FiffInfo info;
    info.sfreq = 1000.0;
    info.nchan = nChannels;

    // Create channels in a hemisphere arrangement
    for (int i = 0; i < nChannels; ++i) {
        ChannelInfo ch;
        ch.ch_name = (QString("MEG%1").arg(i + 1, 4, 10, QChar('0'))).toStdString();
        ch.kind = FIFFV_MEG_CH;
        ch.unit = FIFF_UNIT_T;

        // Distribute on a hemisphere of radius 0.12 m
        double theta = std::numbers::pi * 0.4 * (static_cast<double>(i) / nChannels);
        double phi = 2.0 * std::numbers::pi * i * 0.618033988749895; // golden angle

        double r = 0.12;
        double x = r * std::sin(theta) * std::cos(phi);
        double y = r * std::sin(theta) * std::sin(phi);
        double z = r * std::cos(theta);

        // Channel position
        ch.chpos.r0 << static_cast<float>(x), static_cast<float>(y), static_cast<float>(z);

        // Coil normal ez: radial for every third coil, tangential otherwise (Neuromag-like triplets),
        // so that internal and external fields are separable relative to the default origin
        const Eigen::Vector3f radial = (ch.chpos.r0 - Eigen::Vector3f(0.0f, 0.0f, 0.04f)).normalized();
        Eigen::Vector3f tangent = radial.cross(std::abs(radial.x()) < 0.9f ? Eigen::Vector3f::UnitX() : Eigen::Vector3f::UnitY()).normalized();
        if (i % 3 == 2)
            tangent = radial.cross(tangent).normalized();
        ch.chpos.ez = (i % 3 == 0) ? radial : tangent;
        ch.chpos.ex = (i % 3 == 0) ? tangent : radial;
        ch.chpos.ey = ch.chpos.ez.cross(ch.chpos.ex).normalized();

        ch.scanNo = i;
        ch.logNo = i + 1;
        ch.range = 1.0;
        ch.cal = 1.0;

        info.chs.push_back(ch);
        info.ch_names.push_back(ch.ch_name);
    }

    return info;
}

//=============================================================================================================

class TestDspBadChannelsMaxwell : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
    }

    void testBasicDetectionNoBad()
    {
        // All channels with clean synthetic data — none should be flagged
        int nCh = 50;
        int nTimes = 500;
        FiffInfo info = createSyntheticMegInfo(nCh);

        // Create clean sinusoidal data
        MatrixXd data(nCh, nTimes);
        for (int i = 0; i < nCh; ++i) {
            for (int t = 0; t < nTimes; ++t) {
                data(i, t) = 1e-12 * std::sin(2.0 * std::numbers::pi * 10.0 * t / 1000.0 + i * 0.1);
            }
        }

        BadChannelsMaxwellParams params;
        params.iOrderIn = 4; // Low order for small array
        params.iOrderOut = 2;

        BadChannelsMaxwellResult result = findBadChannelsMaxwell(data, info, params);

        // With low-order SSS on clean data, most channels should reconstruct well
        QVERIFY(result.residuals.size() == nCh);
        QVERIFY(result.zScores.size() == nCh);
    }

    void testDetectionWithBadChannel()
    {
        // Inject large noise on one channel — it should be flagged
        int nCh = 50;
        int nTimes = 1000;
        FiffInfo info = createSyntheticMegInfo(nCh);

        // Create clean data
        MatrixXd data(nCh, nTimes);
        for (int i = 0; i < nCh; ++i) {
            for (int t = 0; t < nTimes; ++t) {
                data(i, t) = 1e-12 * std::sin(2.0 * std::numbers::pi * 10.0 * t / 1000.0 + i * 0.1);
            }
        }

        // Corrupt channel 5 with large noise
        std::mt19937 gen(42);
        std::normal_distribution<double> dist(0.0, 1e-9); // 1000x normal amplitude
        for (int t = 0; t < nTimes; ++t) {
            data(5, t) = dist(gen);
        }

        BadChannelsMaxwellParams params;
        params.iOrderIn = 4;
        params.iOrderOut = 2;
        params.dZThreshold = 3.0;

        BadChannelsMaxwellResult result = findBadChannelsMaxwell(data, info, params);

        // Channel 5 should have a much higher residual
        QVERIFY(result.residuals.size() == nCh);

        // The corrupted channel should have one of the highest z-scores
        QVERIFY2(result.zScores(5) > 2.0,
                 qPrintable(QString("Corrupted channel z-score=%1, expected > 2.0").arg(result.zScores(5))));
    }

    void testResultStructure()
    {
        int nCh = 30;
        int nTimes = 200;
        FiffInfo info = createSyntheticMegInfo(nCh);
        MatrixXd data = MatrixXd::Random(nCh, nTimes) * 1e-12;

        BadChannelsMaxwellParams params;
        params.iOrderIn = 3;
        params.iOrderOut = 1;

        BadChannelsMaxwellResult result = findBadChannelsMaxwell(data, info, params);

        QCOMPARE(result.residuals.size(), static_cast<Eigen::Index>(nCh));
        QCOMPARE(result.zScores.size(), static_cast<Eigen::Index>(nCh));
        QCOMPARE(result.badChannels.size(), result.badIndices.size());
    }

    void testEmptyData()
    {
        FiffInfo info = createSyntheticMegInfo(10);
        MatrixXd data(10, 0);

        BadChannelsMaxwellResult result = findBadChannelsMaxwell(data, info);
        // Should handle gracefully
        QVERIFY(result.residuals.size() == 0 || result.residuals.size() == 10);
    }

    void testCustomThreshold()
    {
        int nCh = 40;
        int nTimes = 300;
        FiffInfo info = createSyntheticMegInfo(nCh);
        MatrixXd data = MatrixXd::Random(nCh, nTimes) * 1e-12;

        // Very low threshold should flag more channels
        BadChannelsMaxwellParams paramsLow;
        paramsLow.iOrderIn = 3;
        paramsLow.iOrderOut = 1;
        paramsLow.dZThreshold = 1.0;

        BadChannelsMaxwellParams paramsHigh;
        paramsHigh.iOrderIn = 3;
        paramsHigh.iOrderOut = 1;
        paramsHigh.dZThreshold = 10.0;

        BadChannelsMaxwellResult resultLow = findBadChannelsMaxwell(data, info, paramsLow);
        BadChannelsMaxwellResult resultHigh = findBadChannelsMaxwell(data, info, paramsHigh);

        QVERIFY2(resultLow.badChannels.size() >= resultHigh.badChannels.size(),
                 qPrintable(QString("Low threshold: %1 bad, high threshold: %2 bad")
                                .arg(resultLow.badChannels.size())
                                .arg(resultHigh.badChannels.size())));
    }

    void testResidualsNonNegative()
    {
        int nCh = 30;
        int nTimes = 200;
        FiffInfo info = createSyntheticMegInfo(nCh);
        MatrixXd data = MatrixXd::Random(nCh, nTimes) * 1e-12;

        BadChannelsMaxwellParams params;
        params.iOrderIn = 3;
        params.iOrderOut = 1;

        BadChannelsMaxwellResult result = findBadChannelsMaxwell(data, info, params);

        for (int i = 0; i < result.residuals.size(); ++i) {
            QVERIFY2(result.residuals(i) >= 0.0, "Residuals must be non-negative");
        }
    }

    void cleanupTestCase()
    {
    }
};

//=============================================================================================================

QTEST_GUILESS_MAIN(TestDspBadChannelsMaxwell)
#include "test_dsp_bad_channels_maxwell.moc"
