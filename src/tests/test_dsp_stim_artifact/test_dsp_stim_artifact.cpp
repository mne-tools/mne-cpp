//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_stim_artifact.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Tests for fix_stim_artifact.
 *
 * The windows follow mne.preprocessing.fix_stim_artifact: samples ceil(sfreq * tmin) ... ceil(sfreq * tmax),
 * the last excluded, around each event. Its comparison with MNE-Python on the sample data is in
 * test_dsp_preprocessing_python.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/dsp/artifacts/stim_artifact.h>
#include <mne/math/math_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
/**
 * @brief Tests for fix_stim_artifact function.
 */
class TestDspStimArtifact
{
public:
    void linear_interpolatesUpToTheLastSample()
    {
        std::array<double, 40> samples{};
        const MatrixView<double> data(samples.data(), 2, 20);
        for (int s = 0; s < 20; ++s) {
            data[0, s] = s;
            data[1, s] = 2.0 * s;
        }
        for (int s = 6; s < 10; ++s) {
            data[0, s] = data[1, s] = 999.0;
        }
        constexpr std::array event{5, 0, 1};
        const MatrixView<const int> events(event.data(), 1, 3);
        MNE_VERIFY(fix_stim_artifact(data, events, 1000.0, -1, 0.0, 0.005).has_value());
        for (int s = 0; s < 20; ++s) {
            MNE_VERIFY(std::abs(data[0, s] - s) < 1e-12 && std::abs(data[1, s] - 2.0 * s) < 1e-12);
        }
    }

    void window_tapersWithOneMinusHann()
    {
        // 1 - hann(4) at the ends of the window [5, 10): 1, 0.25, 0, 0.25, 1
        std::array<double, 20> samples;
        samples.fill(1.0);
        const MatrixView<double> data(samples.data(), 1, samples.size());
        constexpr std::array event{5, 0, 1};
        const MatrixView<const int> events(event.data(), 1, 3);
        MNE_VERIFY(fix_stim_artifact(data, events, 1000.0, -1, 0.0, 0.005, StimArtifactMode::Window).has_value());
        const double expected[] = {1.0, 1.0, 0.25, 0.0, 0.25, 1.0, 1.0};
        for (int s = 4; s <= 10; ++s) {
            MNE_COMPARE(samples[s], expected[s - 4]);
        }
    }

    void constant_usesTheBaselineMean()
    {
        // baseline (-4 ms, -1 ms) of the event at 10: samples 6, 7, 8
        std::array<double, 30> samples;
        for (std::size_t s = 0; s < samples.size(); ++s) {
            samples[s] = static_cast<double>(s);
        }
        const MatrixView<double> data(samples.data(), 1, samples.size());
        constexpr std::array event{10, 0, 1};
        const MatrixView<const int> events(event.data(), 1, 3);
        MNE_VERIFY(fix_stim_artifact(data, events, 1000.0, -1, 0.0, 0.003, StimArtifactMode::Constant, std::pair{-0.004, -0.001}).has_value());
        for (int s = 10; s < 13; ++s) {
            MNE_COMPARE(samples[s], 7.0);
        }
        MNE_COMPARE(samples[13], 13.0);
    }

    void eventIdFirstSampAndPicks_selectTheWindows()
    {
        // events in samples of the recording (first_samp 100); only id 2 and only the second row
        std::array<double, 80> samples;
        samples.fill(1.0);
        const MatrixView<double> data(samples.data(), 2, 40);
        constexpr std::array values{105, 120, 0, 0, 1, 2};
        const MatrixView<const int> events(values.data(), 2, 3);
        constexpr std::array picks{1};
        // ceil(1000 * -0.0025) = -2: the window starts 2 samples before the event
        MNE_VERIFY(fix_stim_artifact(data, events, 1000.0, 2, -0.0025, 0.003, StimArtifactMode::Window, std::nullopt, 100, picks).has_value());
        for (std::size_t s = 0; s < data.extent(1); ++s) {
            MNE_COMPARE((data[0, s]), 1.0);
            const double expected = s == 20 ? 0.0 : (s == 19 || s == 21) ? 0.25
                                                                         : 1.0;
            MNE_COMPARE((data[1, s]), expected);
        }
    }

    void invalidArguments_areRejected()
    {
        std::array<double, 20> samples;
        samples.fill(1.0);
        const MatrixView<double> data(samples.data(), 1, samples.size());
        constexpr std::array event{10, 0, 1};
        const MatrixView<const int> events(event.data(), 1, 3);
        MNE_VERIFY(!fix_stim_artifact(data, {}, 1000.0).has_value());
        MNE_VERIFY(!fix_stim_artifact(data, events, std::numeric_limits<double>::infinity()).has_value());
        MNE_VERIFY(!fix_stim_artifact(data, events, 1000.0, -1, std::numeric_limits<double>::quiet_NaN(), 0.005).has_value());
        MNE_VERIFY(!fix_stim_artifact(data, events, 1000.0, -1, 0.0, 0.003, StimArtifactMode::Window).has_value());
        MNE_VERIFY(!fix_stim_artifact(data, events, 1000.0, -1, 0.0, 0.005, StimArtifactMode::Constant).has_value());
        MNE_VERIFY(!fix_stim_artifact(data, events, 1000.0, -1, 0.0, 0.0).has_value());
        MNE_VERIFY(!fix_stim_artifact(data, events, 1000.0, -1, 0.0, 0.010).has_value());
        MNE_VERIFY(!fix_stim_artifact(data, events, 1000.0, -1, -0.011, 0.002).has_value());
        constexpr std::array picks{3};
        MNE_VERIFY(!fix_stim_artifact(data, events, 1000.0, -1, 0.0, 0.002, StimArtifactMode::Linear, std::nullopt, 0, picks).has_value());
        MNE_VERIFY(!fix_stim_artifact(data, events, 1000.0, -1, 0.0, 0.002, StimArtifactMode::Constant, std::pair{-0.020, -0.001}).has_value());
        MNE_VERIFY(std::ranges::all_of(samples, [](double x) { return x == 1.0; }));
    }

    void invalidLaterWindow_leavesEarlierSamplesIntact()
    {
        std::array<double, 12> samples;
        samples.fill(1.0);
        const MatrixView<double> data(samples.data(), 1, samples.size());
        constexpr std::array values{2, 9, 0, 0, 1, 2};
        const MatrixView<const int> events(values.data(), 2, 3);
        MNE_VERIFY(!fix_stim_artifact(data, events, 1000.0, -1, 0.0, 0.004, StimArtifactMode::Window).has_value());
        MNE_VERIFY(std::ranges::all_of(samples, [](double x) { return x == 1.0; }));
        MNE_VERIFY(fix_stim_artifact(data, events, 1000.0, 1, 0.0, 0.004, StimArtifactMode::Window).has_value());
        MNE_COMPARE(samples[3], 0.25);
        MNE_COMPARE(samples[4], 0.25);
    }
};

//=============================================================================================================

MNE_TEST_MAIN(TestDspStimArtifact,
              MNE_TEST(linear_interpolatesUpToTheLastSample),
              MNE_TEST(window_tapersWithOneMinusHann),
              MNE_TEST(constant_usesTheBaselineMean),
              MNE_TEST(eventIdFirstSampAndPicks_selectTheWindows),
              MNE_TEST(invalidArguments_areRejected),
              MNE_TEST(invalidLaterWindow_leavesEarlierSamplesIntact))
