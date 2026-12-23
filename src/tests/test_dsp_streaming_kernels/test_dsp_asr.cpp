//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_asr.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Frozen EEG ASR: independent NumPy oracle, raw preservation and stream boundaries (T32.2).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/dsp/artifacts/asr_p.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace
{
using Eigen::MatrixXd;
using mne::detail::ASR;
using Status = ASR::Status;

// 256 Hz, integer cycles per 64 samples. In microvolts the three clean channels have covariance
// [[1.25, 2, 0], [2, 4, 0], [0, 0, .5625]] regardless of the phase of each source.
Eigen::RowVectorXd tone(int samples, int hz, double phase)
{
    Eigen::RowVectorXd wave(samples);
    for (int i = 0; i < samples; ++i) {
        wave(i) = std::numbers::sqrt2 * std::sin(2.0 * std::numbers::pi * hz * i / 256.0 + phase);
    }
    return wave;
}

MatrixXd eeg(int samples, double phase)
{
    MatrixXd data(3, samples);
    const auto shared = tone(samples, 8, phase);
    data.row(0) = shared + 0.5 * tone(samples, 12, phase);
    data.row(1) = 2.0 * shared;
    data.row(2) = 0.75 * tone(samples, 20, phase);
    return 1e-6 * data;
}

MatrixXd identity_calibration()
{
    MatrixXd clean(3, 4);
    clean << 1, -1, 1, -1,
        1, 1, -1, -1,
        1, -1, -1, 1;
    return clean;
}
} // namespace

class TestASR
{
public:
    void injectedBurst()
    {
        const MatrixXd calibration = eeg(256, 0.0);
        const MatrixXd clean = eeg(192, 0.7);
        MatrixXd burst = MatrixXd::Zero(3, 64);
        burst.row(0) = 20e-6 * tone(64, 36, 0.3);
        MatrixXd input = clean;
        input.middleCols(64, 64) += burst;
        const MatrixXd original = input;
        ASR asr(calibration, 64, 4.0);
        const auto windows = asr.process(256, input);
        MNE_VERIFY(input == original);
        MNE_COMPARE(windows.size(), 3u);
        for (int i = 0; i < 3; ++i) {
            MNE_COMPARE(windows[i].first, 256 + 64 * i);
            MNE_VERIFY(windows[i].raw == original.middleCols(64 * i, 64));
            if (i != 1) {
                MNE_COMPARE(windows[i].status, Status::WithinThreshold);
                MNE_VERIFY(!windows[i].reconstruction);
                MNE_VERIFY(windows[i].raw == clean.middleCols(64 * i, 64));
            }
        }
        const auto& affected = windows[1];
        MNE_COMPARE(affected.status, Status::Reconstructed);
        MNE_COMPARE(affected.rejected, 1);
        MNE_VERIFY(affected.reconstruction);
        // Independent mixing-matrix oracle (NumPy 2.5.5, C given above, in microvolts squared):
        // d,U = np.linalg.eigh(C); M = (U*np.sqrt(d)) @ U.T
        // s,V = np.linalg.eigh(C + np.diag([400.,0.,0.]))
        // V = V[:,s <= 16*np.diag(V.T @ C @ V)]
        // R = M @ np.linalg.pinv(V.T @ M) @ V.T
        Eigen::Matrix3d oracle;
        oracle << -0.00252199903127954, 0.5009447545550906, 0.0,
            -0.00504718232380505, 1.00252199903128, 0.0,
            0.0, 0.0, 1.0;
        const auto& estimate = *affected.reconstruction;
        MNE_VERIFY(estimate.isApprox(oracle * affected.raw, 1e-12));
        // Separate the injected waveform by temporal orthogonality, including leakage into other channels.
        const auto carrier = burst.row(0).normalized();
        const MatrixXd residual = (estimate * carrier.transpose()) * carrier;
        const auto reference = clean.middleCols(64, 64);
        const double distortion = (estimate - residual - reference).norm() / reference.norm();
        MNE_VERIFY(std::abs(residual.norm() / burst.norm() - 0.005642209542679631) < 1e-12);
        MNE_VERIFY(std::abs(distortion - 0.20791617756890948) < 1e-12);
        MNE_VERIFY(std::abs((estimate - reference).norm() / reference.norm() - 0.21311945042181574) < 1e-12);

        // No estimate before the 64th sample (63 samples = 246.09375 ms worst-case). Replay a checkpoint
        // mid-burst, first sample-by-sample and then in one block crossing the window boundary.
        MNE_VERIFY(!asr.reset());
        MNE_VERIFY(asr.process(320, affected.raw.leftCols(17)).empty());
        auto replay = asr;
        for (int i = 17; i < 63; ++i) {
            MNE_VERIFY(asr.process(320 + i, affected.raw.col(i)).empty());
        }
        const auto last = asr.process(383, affected.raw.rightCols(1));
        const auto split = replay.process(337, input.rightCols(111));
        MNE_COMPARE(last.size(), 1u);
        MNE_COMPARE(split.size(), 2u);
        MNE_COMPARE(last[0].first, 320);
        MNE_COMPARE(split[1].first, 384);
        MNE_VERIFY(last[0].reconstruction && split[0].reconstruction);
        MNE_VERIFY(*last[0].reconstruction == estimate);
        MNE_VERIFY(*split[0].reconstruction == estimate);
        MNE_VERIFY(split[1].raw == windows[2].raw);
    }

    void spanningStep()
    {
        // A unipolar step across a window boundary is orthogonal in time to each four-sample cycle.
        // Each second moment is I + (25/2) a a^T. Centering per window would miss it at cutoff 3.
        const MatrixXd clean = identity_calibration().replicate(1, 4);
        const Eigen::Vector3d axis = Eigen::Vector3d(2.0, -1.0, 2.0) / 3.0;
        MatrixXd input = clean;
        input.middleCols(4, 8).colwise() += 5.0 * axis;
        ASR asr(clean, 8, 3.0);
        const auto windows = asr.process(16, input);
        MNE_COMPARE(windows.size(), 2u);
        const MatrixXd expected = (Eigen::Matrix3d::Identity() - axis * axis.transpose()) * clean.leftCols(8);
        for (const auto& window : windows) {
            MNE_COMPARE(window.rejected, 1);
            MNE_VERIFY(window.reconstruction);
            MNE_VERIFY(window.reconstruction->isApprox(expected, 1e-12));
        }
    }

    void thresholdAndRank()
    {
        const MatrixXd clean = identity_calibration();
        const Eigen::Vector3d offset(7.0, 3.0, -2.0);
        ASR asr(clean.colwise() + offset, 4, 4.0);
        MatrixXd input = clean;
        input.row(0) *= 4.0;
        input.row(1) *= 8.0;
        input.row(2) *= 16.0;
        const auto partial = asr.process(0, input.colwise() + offset);
        MNE_COMPARE(partial.size(), 1u);
        MNE_COMPARE(partial[0].rejected, 2);
        MNE_VERIFY(partial[0].reconstruction);
        MatrixXd expected = input;
        expected.bottomRows(2).setZero();
        MNE_VERIFY(*partial[0].reconstruction == (expected.colwise() + offset));
        const auto all = asr.process(4, (10.0 * clean).colwise() + offset);
        MNE_COMPARE(all.size(), 1u);
        MNE_COMPARE(all[0].status, Status::NoRetainedDirection);
        MNE_VERIFY(!all[0].reconstruction);
        MNE_VERIFY(all[0].raw == ((10.0 * clean).colwise() + offset));
    }

    void discontinuities()
    {
        const MatrixXd clean = identity_calibration();
        ASR asr(clean, 4, 3.0);
        MNE_VERIFY(asr.process(10, clean.leftCols(2)).empty());
        const auto gap = asr.process(20, clean.leftCols(3));
        MNE_COMPARE(gap.size(), 2u);
        MNE_COMPARE(gap[0].first, 10);
        MNE_COMPARE(gap[0].status, Status::Incomplete);
        MNE_VERIFY(gap[0].raw == clean.leftCols(2));
        MNE_COMPARE(gap[1].status, Status::Gap);
        MNE_COMPARE(gap[1].first, 20);
        MNE_COMPARE(gap[1].raw.cols(), 0);
        MatrixXd block(3, 6);
        block << clean.col(0), clean, clean.col(1);
        block(1, 0) = std::numeric_limits<double>::quiet_NaN();
        const auto restart = asr.process(23, block);
        MNE_COMPARE(restart.size(), 3u);
        MNE_COMPARE(restart[0].status, Status::Incomplete);
        MNE_VERIFY(restart[0].raw == clean.leftCols(3));
        MNE_COMPARE(restart[1].status, Status::InvalidSample);
        MNE_COMPARE(restart[1].first, 23);
        MNE_VERIFY(std::isnan(restart[1].raw(1, 0)));
        MNE_COMPARE(restart[2].first, 24);
        MNE_COMPARE(restart[2].status, Status::WithinThreshold);
        MNE_VERIFY(restart[2].raw == clean);
        const auto tail = asr.reset();
        MNE_VERIFY(tail && tail->first == 28 && tail->raw == clean.col(1));
        MNE_VERIFY(!asr.reset());
    }

    void invalidInputs()
    {
        const MatrixXd clean = identity_calibration();
        const double inf = std::numeric_limits<double>::infinity();
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, ASR(clean, 4, inf));
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, ASR(clean, 4, 1.0));
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, ASR(clean, 1, 4.0));
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, ASR(clean.leftCols(3), 4, 4.0));
        MatrixXd bad = clean;
        bad.row(1) = bad.row(0);
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, ASR(bad, 4, 4.0));
        bad(1, 0) = inf;
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, ASR(bad, 4, 4.0));
        ASR asr(clean, 4, 4.0);
        MNE_VERIFY(asr.process(0, clean.leftCols(1)).empty());
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, (void)asr.process(0, clean));
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, (void)asr.process(1, clean.topRows(2)));
        constexpr auto end = std::numeric_limits<std::int64_t>::max();
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, (void)asr.process(end - 2, clean));
        const auto intact = asr.process(1, clean.rightCols(3));
        MNE_COMPARE(intact.size(), 1u);
        MNE_VERIFY(intact[0].raw == clean);
        const auto overflow = asr.process(end - 3, 1e200 * clean);
        MNE_COMPARE(overflow.size(), 2u);
        MNE_COMPARE(overflow[0].status, Status::Gap);
        MNE_COMPARE(overflow[1].status, Status::NumericalFailure);
        MNE_VERIFY(!overflow[1].reconstruction);
        MNE_VERIFY(overflow[1].raw == 1e200 * clean);
    }
};

MNE_TEST_MAIN(TestASR, MNE_TEST(injectedBurst), MNE_TEST(spanningStep), MNE_TEST(thresholdAndRank), MNE_TEST(discontinuities), MNE_TEST(invalidInputs))
