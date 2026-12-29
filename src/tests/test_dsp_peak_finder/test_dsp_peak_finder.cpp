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

#include "../common/mne_test.h"
#include <mne/dsp/peak_finder.h>
#include <mne/math/matrix.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
/**
 * @brief Tests for peak finder.
 */
class TestDspPeakFinder
{
public:
    void initTestCase()
    {
    }

    void testSineWavePeaks()
    {
        // Sine wave with 3 complete cycles: should have 3 peaks
        const int n = 300;
        Vector<double> data(n);
        for (int i = 0; i < n; ++i) {
            data[i] = std::sin(2.0 * std::numbers::pi * 3.0 * static_cast<double>(i) / static_cast<double>(n));
        }

        auto peaks = peak_finder(data);
        MNE_COMPARE(peaks.size(), 3);

        // Peaks should be near +1.0
        for (const auto& peak : peaks) {
            MNE_VERIFY2(std::abs(peak.second - 1.0) < 0.05,
                        std::format("Peak value={}, expected ~1.0", peak.second));
        }
    }

    void testMinHeightFilter()
    {
        constexpr double data[] = {0, 1, 0, 0.3, 0, 2, 0, 0.5, 0, 3, 0};

        PeakFinderParams params;
        params.dMinHeight = 1.5;

        auto peaks = peak_finder(data, params);
        MNE_COMPARE(peaks.size(), 2); // Only peaks at 2.0 and 3.0
        MNE_COMPARE(peaks[0].first, 5);
        MNE_COMPARE(peaks[1].first, 9);
    }

    void testMinDistanceFilter()
    {
        // Many closely spaced peaks
        Vector<double> data(20);
        for (int i = 0; i < 20; ++i) {
            data[i] = (i % 2 == 0) ? 0.0 : 1.0;
        }
        // Make some peaks taller
        data[5] = 3.0;
        data[15] = 2.0;

        PeakFinderParams params;
        params.iMinDistance = 5;

        auto peaks = peak_finder(data, params);

        // Check minimum distance between peaks
        for (int i = 1; i < std::ssize(peaks); ++i) {
            int dist = peaks[i].first - peaks[i - 1].first;
            MNE_VERIFY2(dist >= 5,
                        std::format("Distance={} < minDistance=5", dist));
        }

        params.iMinDistance = std::numeric_limits<int>::max();
        MNE_COMPARE(peak_finder(data, params), (std::vector<std::pair<int, double>>{{5, 3.0}}));
    }

    void testProminenceFilter()
    {
        // Signal with peaks of varying prominence
        Vector<double> data(30);
        data[5] = 1.0;  // Low prominence (between zeros)
        data[15] = 5.0; // High prominence
        data[14] = 4.5; // Shoulder — makes prominence of peak at 15 = 5-0=5
        data[25] = 0.5; // Very low prominence

        PeakFinderParams params;
        params.dProminence = 2.0;

        MNE_COMPARE(peak_finder(data, params), (std::vector<std::pair<int, double>>{{15, 5.0}}));
    }

    void testEmptySignal()
    {
        MNE_VERIFY(peak_finder({}).empty());
        MNE_VERIFY(peak_finder_mne({}).empty());
        constexpr double data[] = {1, 0};
        auto peaks = peak_finder(data);
        MNE_VERIFY(peaks.empty());
    }

    void testFlatSignal()
    {
        const std::vector<double> data(100, 5.0);
        auto peaks = peak_finder(data);
        MNE_VERIFY(peaks.empty());
    }

    void testSinglePeak()
    {
        constexpr double data[] = {0, 1, 3, 1, 0};
        auto peaks = peak_finder(data);
        MNE_COMPARE(peaks.size(), 1);
        MNE_COMPARE(peaks[0].first, 2);
        MNE_COMPARE(peaks[0].second, 3.0);
    }

    void testProminenceComputation()
    {
        constexpr double data[] = {0, 3, 0, 1, 0, 5, 0, 2, 0};
        const auto proms = peak_prominences(data, std::array{1, 3, 5, 7});
        MNE_COMPARE(proms.size(), 4);
        MNE_COMPARE(proms[2], 5.0);
        MNE_COMPARE(proms[1], 1.0);
        MNE_VERIFY_THROWS_EXCEPTION(std::out_of_range, peak_prominences(data, std::array{-1}));
        MNE_VERIFY_THROWS_EXCEPTION(std::out_of_range, peak_prominences(data, std::array{9}));
    }

    void testSignalWindow()
    {
        // MNE-Python 1.13.2: peak_finder(x[3:], 1.5, -1), including both endpoints.
        constexpr double x[] = {0, 1, 3, 2, 2, 5, 1, 0, 4, 4, 1, 0, 2.5, 0};
        const auto window = VectorView<const double>(x).subspan(3);
        MNE_COMPARE(peak_finder_mne(window), (std::vector<std::pair<int, double>>{{2, 5}, {5, 4}, {9, 2.5}}));
        MNE_COMPARE(peak_finder_mne(window, 1.5, -1), (std::vector<std::pair<int, double>>{{0, 2}, {4, 0}, {8, 0}, {10, 0}}));
        MNE_COMPARE(peak_finder(window), (std::vector<std::pair<int, double>>{{2, 5}, {9, 2.5}}));
        const auto proms = peak_prominences(window, std::array{9, 2});
        MNE_COMPARE(proms[0], 2.5);
        MNE_COMPARE(proms[1], 3.0);
    }

    void testPeaksSortedByIndex()
    {
        Vector<double> data(100);
        for (int i = 0; i < 100; ++i) {
            data[i] = std::sin(2.0 * std::numbers::pi * 5.0 * static_cast<double>(i) / 100.0);
        }

        auto peaks = peak_finder(data);
        for (int i = 1; i < std::ssize(peaks); ++i) {
            MNE_VERIFY(peaks[i].first > peaks[i - 1].first);
        }
    }

    void cleanupTestCase()
    {
    }
};

//=============================================================================================================

MNE_TEST_MAIN(TestDspPeakFinder, MNE_TEST(testSineWavePeaks), MNE_TEST(testMinHeightFilter), MNE_TEST(testMinDistanceFilter), MNE_TEST(testProminenceFilter), MNE_TEST(testEmptySignal), MNE_TEST(testFlatSignal), MNE_TEST(testSinglePeak), MNE_TEST(testProminenceComputation), MNE_TEST(testSignalWindow), MNE_TEST(testPeaksSortedByIndex))
