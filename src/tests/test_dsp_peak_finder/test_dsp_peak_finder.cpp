//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_peak_finder.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Tests for peak finder.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/dsp/peak_finder.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QObject>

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
/**
 * @brief Tests for peak finder.
 */
class TestDspPeakFinder : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
    }

    void testSineWavePeaks()
    {
        // Sine wave with 3 complete cycles: should have 3 peaks
        const int n = 300;
        VectorXd data(n);
        for (int i = 0; i < n; ++i) {
            data(i) = std::sin(2.0 * std::numbers::pi * 3.0 * static_cast<double>(i) / static_cast<double>(n));
        }

        auto peaks = peak_finder(data);
        QCOMPARE(peaks.size(), 3);

        // Peaks should be near +1.0
        for (const auto& peak : peaks) {
            QVERIFY2(std::abs(peak.second - 1.0) < 0.05,
                     qPrintable(QString("Peak value=%1, expected ~1.0").arg(peak.second)));
        }
    }

    void testMinHeightFilter()
    {
        VectorXd data(11);
        data << 0, 1, 0, 0.3, 0, 2, 0, 0.5, 0, 3, 0;

        PeakFinderParams params;
        params.dMinHeight = 1.5;

        auto peaks = peak_finder(data, params);
        QCOMPARE(peaks.size(), 2); // Only peaks at 2.0 and 3.0
        QCOMPARE(peaks[0].first, 5);
        QCOMPARE(peaks[1].first, 9);
    }

    void testMinDistanceFilter()
    {
        // Many closely spaced peaks
        VectorXd data(20);
        for (int i = 0; i < 20; ++i) {
            data(i) = (i % 2 == 0) ? 0.0 : 1.0;
        }
        // Make some peaks taller
        data(5) = 3.0;
        data(15) = 2.0;

        PeakFinderParams params;
        params.iMinDistance = 5;

        auto peaks = peak_finder(data, params);

        // Check minimum distance between peaks
        for (int i = 1; i < std::ssize(peaks); ++i) {
            int dist = peaks[i].first - peaks[i - 1].first;
            QVERIFY2(dist >= 5,
                     qPrintable(QString("Distance=%1 < minDistance=5").arg(dist)));
        }
    }

    void testProminenceFilter()
    {
        // Signal with peaks of varying prominence
        VectorXd data(30);
        data.setZero();
        data(5) = 1.0;  // Low prominence (between zeros)
        data(15) = 5.0; // High prominence
        data(14) = 4.5; // Shoulder — makes prominence of peak at 15 = 5-0=5
        data(25) = 0.5; // Very low prominence

        PeakFinderParams params;
        params.dProminence = 2.0;

        auto peaks = peak_finder(data, params);

        // Only the high-prominence peak should remain
        bool foundBigPeak = false;
        for (const auto& peak : peaks) {
            if (peak.first == 15)
                foundBigPeak = true;
        }
        QVERIFY2(foundBigPeak, "Should find the prominent peak at index 15");
    }

    void testEmptySignal()
    {
        VectorXd data(2);
        data << 1, 0;
        auto peaks = peak_finder(data);
        QVERIFY(peaks.empty());
    }

    void testFlatSignal()
    {
        VectorXd data = VectorXd::Constant(100, 5.0);
        auto peaks = peak_finder(data);
        QVERIFY(peaks.empty());
    }

    void testSinglePeak()
    {
        VectorXd data(5);
        data << 0, 1, 3, 1, 0;
        auto peaks = peak_finder(data);
        QCOMPARE(peaks.size(), 1);
        QCOMPARE(peaks[0].first, 2);
        QCOMPARE(peaks[0].second, 3.0);
    }

    void testProminenceComputation()
    {
        VectorXd data(9);
        data << 0, 3, 0, 1, 0, 5, 0, 2, 0;

        std::vector<int> peakIdx = {1, 3, 5, 7};
        VectorXd proms = peak_prominences(data, peakIdx);

        QCOMPARE(proms.size(), static_cast<Eigen::Index>(4));
        // Peak at 5 (value=5.0) has prominence 5.0 (goes down to 0)
        QVERIFY(std::abs(proms(2) - 5.0) < 0.01);
        // Peak at 3 (value=1.0) has prominence 1.0 (between higher peaks)
        QVERIFY(std::abs(proms(1) - 1.0) < 0.01);
    }

    void testPeaksSortedByIndex()
    {
        VectorXd data(100);
        for (int i = 0; i < 100; ++i) {
            data(i) = std::sin(2.0 * std::numbers::pi * 5.0 * static_cast<double>(i) / 100.0);
        }

        auto peaks = peak_finder(data);
        for (int i = 1; i < std::ssize(peaks); ++i) {
            QVERIFY(peaks[i].first > peaks[i - 1].first);
        }
    }

    void cleanupTestCase()
    {
    }
};

//=============================================================================================================

QTEST_GUILESS_MAIN(TestDspPeakFinder)
#include "test_dsp_peak_finder.moc"
