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

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * @brief Tests for fix_stim_artifact function.
 */
class TestDspStimArtifact
{
public:
    void linear_interpolatesUpToTheLastSample()
    {
        MatrixXd data(2, 20);
        for (int s = 0; s < 20; ++s) {
            data(0, s) = s;
            data(1, s) = 2.0 * s;
        }
        data.block(0, 6, 2, 4).setConstant(999.0);
        MatrixXi events(1, 3);
        events << 5, 0, 1;
        MNE_VERIFY(fix_stim_artifact(data, events, 1000.0, -1, 0.0, 0.005).has_value());
        for (int s = 5; s <= 10; ++s) {
            MNE_VERIFY(std::abs(data(0, s) - s) < 1e-12 && std::abs(data(1, s) - 2.0 * s) < 1e-12);
        }
    }

    void window_tapersWithOneMinusHann()
    {
        // 1 - hann(4) at the ends of the window [5, 10): 1, 0.25, 0, 0.25, 1
        MatrixXd data = MatrixXd::Ones(1, 20);
        MatrixXi events(1, 3);
        events << 5, 0, 1;
        MNE_VERIFY(fix_stim_artifact(data, events, 1000.0, -1, 0.0, 0.005, StimArtifactMode::Window).has_value());
        const double expected[] = {1.0, 1.0, 0.25, 0.0, 0.25, 1.0, 1.0};
        for (int s = 4; s <= 10; ++s) {
            MNE_COMPARE(data(0, s), expected[s - 4]);
        }
    }

    void constant_usesTheBaselineMean()
    {
        // baseline (-4 ms, -1 ms) of the event at 10: samples 6, 7, 8
        MatrixXd data(1, 30);
        for (int s = 0; s < 30; ++s) {
            data(0, s) = s;
        }
        MatrixXi events(1, 3);
        events << 10, 0, 1;
        MNE_VERIFY(fix_stim_artifact(data, events, 1000.0, -1, 0.0, 0.003, StimArtifactMode::Constant, std::pair{-0.004, -0.001}).has_value());
        for (int s = 10; s < 13; ++s) {
            MNE_COMPARE(data(0, s), 7.0);
        }
        MNE_COMPARE(data(0, 13), 13.0);
    }

    void eventIdFirstSampAndPicks_selectTheWindows()
    {
        // events in samples of the recording (first_samp 100); only id 2 and only the second row
        MatrixXd data = MatrixXd::Ones(2, 40);
        MatrixXi events(2, 3);
        events << 105, 0, 1, 120, 0, 2;
        // ceil(1000 * -0.0025) = -2: the window starts 2 samples before the event
        MNE_VERIFY(fix_stim_artifact(data, events, 1000.0, 2, -0.0025, 0.003, StimArtifactMode::Window, std::nullopt, 100, RowVectorXi::Constant(1, 1)).has_value());
        MNE_VERIFY(data.row(0).isOnes());
        MNE_COMPARE(data(1, 17), 1.0);
        MNE_COMPARE(data(1, 18), 1.0);
        MNE_COMPARE(data(1, 19), 0.25);
        MNE_COMPARE(data(1, 20), 0.0);
        MNE_COMPARE(data(1, 21), 0.25);
        MNE_COMPARE(data(1, 22), 1.0);
        MNE_COMPARE(data(1, 23), 1.0);
        MNE_COMPARE(data.row(1).head(17).sum(), 17.0);
    }

    void invalidArguments_areRejected()
    {
        MatrixXd data = MatrixXd::Ones(1, 20);
        MatrixXi events(1, 3);
        events << 10, 0, 1;
        MNE_VERIFY(!fix_stim_artifact(data, MatrixXi(0, 3), 1000.0).has_value());
        MNE_VERIFY(!fix_stim_artifact(data, events, 1000.0, -1, 0.0, 0.003, StimArtifactMode::Window).has_value());
        MNE_VERIFY(!fix_stim_artifact(data, events, 1000.0, -1, 0.0, 0.005, StimArtifactMode::Constant).has_value());
        MNE_VERIFY(!fix_stim_artifact(data, events, 1000.0, -1, 0.0, 0.0).has_value());
        MNE_VERIFY(!fix_stim_artifact(data, events, 1000.0, -1, 0.0, 0.010).has_value());
        MNE_VERIFY(!fix_stim_artifact(data, events, 1000.0, -1, -0.011, 0.002).has_value());
        MNE_VERIFY(!fix_stim_artifact(data, events, 1000.0, -1, 0.0, 0.002, StimArtifactMode::Linear, std::nullopt, 0, RowVectorXi::Constant(1, 3)).has_value());
        MNE_VERIFY(!fix_stim_artifact(data, events, 1000.0, -1, 0.0, 0.002, StimArtifactMode::Constant, std::pair{-0.020, -0.001}).has_value());
        MNE_VERIFY(data.isOnes());
    }
};

//=============================================================================================================

MNE_TEST_MAIN(TestDspStimArtifact,
              MNE_TEST(linear_interpolatesUpToTheLastSample),
              MNE_TEST(window_tapersWithOneMinusHann),
              MNE_TEST(constant_usesTheBaselineMean),
              MNE_TEST(eventIdFirstSampAndPicks_selectTheWindows),
              MNE_TEST(invalidArguments_areRejected))
