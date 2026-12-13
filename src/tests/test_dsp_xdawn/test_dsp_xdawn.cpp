//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_xdawn.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March, 2026
 * @brief    Unit tests for xDAWN spatial filtering.
 */


#include "../common/mne_test.h"
#include <mne/core/epochs.h>
#include <mne/dsp/xdawn.h>

#include <Eigen/Dense>

#include <random>
#include <format>
#include <vector>
#include <cmath>

using namespace mne;
using namespace Eigen;

namespace
{

struct SyntheticXdawnData
{
    std::vector<EpochData> epochs;
    MatrixXd targetTemplate;
};

SyntheticXdawnData makeSyntheticEpochs()
{
    const int nEpochs = 40;
    const int nCh = 6;
    const int nSamp = 160;
    const int targetEvent = 1;

    std::mt19937 rng(42);
    std::normal_distribution<double> noiseDist(0.0, 0.8);

    VectorXd spatialPattern(nCh);
    spatialPattern << 2.2, -1.3, 0.8, 0.0, 0.4, -0.2;

    RowVectorXd erp = RowVectorXd::Zero(nSamp);
    for (int t = 0; t < nSamp; ++t) {
        const double x = (static_cast<double>(t) - 70.0) / 10.0;
        erp(t) = std::exp(-0.5 * x * x);
    }

    SyntheticXdawnData out;
    out.targetTemplate = spatialPattern * erp;
    out.epochs.reserve(nEpochs);

    for (int i = 0; i < nEpochs; ++i) {
        EpochData ep;
        ep.event = (i < nEpochs / 2) ? targetEvent : 2;
        ep.tmin = -0.1f;
        ep.tmax = 0.5f;
        ep.bReject = false;
        ep.data = MatrixXd::Zero(nCh, nSamp);

        for (int ch = 0; ch < nCh; ++ch) {
            for (int t = 0; t < nSamp; ++t) {
                ep.data(ch, t) = noiseDist(rng);
            }
        }

        if (ep.event == targetEvent) {
            ep.data += out.targetTemplate;
        }

        out.epochs.push_back(ep);
    }

    return out;
}

[[maybe_unused]] double correlation(const RowVectorXd& a, const RowVectorXd& b)
{
    RowVectorXd ac = a.array() - a.mean();
    RowVectorXd bc = b.array() - b.mean();
    const double denom = ac.norm() * bc.norm();
    if (denom < 1e-12) {
        return 0.0;
    }
    return ac.dot(bc) / denom;
}

double rayleighQuotient(const VectorXd& w, const MatrixXd& signalCov, const MatrixXd& noiseCov)
{
    const double denom = (w.transpose() * noiseCov * w)(0, 0);
    if (std::abs(denom) < 1e-12) {
        return 0.0;
    }

    return (w.transpose() * signalCov * w)(0, 0) / denom;
}

} // anonymous namespace

class TestDspXdawn
{
public:
    void fit_resultDimensions()
    {
        SyntheticXdawnData synth = makeSyntheticEpochs();
        Xdawn res = Xdawn::fit(synth.epochs, 1, 3);

        MNE_VERIFY(res.bValid);
        MNE_COMPARE(res.matFilters.rows(), 6);
        MNE_COMPARE(res.matFilters.cols(), 3);
        MNE_COMPARE(res.matPatterns.rows(), 6);
        MNE_COMPARE(res.matPatterns.cols(), 3);
        MNE_COMPARE(res.matTargetEvoked.rows(), 6);
        MNE_COMPARE(res.matTargetEvoked.cols(), 160);
    }

    void apply_componentDimensions()
    {
        SyntheticXdawnData synth = makeSyntheticEpochs();
        Xdawn res = Xdawn::fit(synth.epochs, 1, 4);
        MatrixXd comp = res.apply(synth.epochs.front().data);

        MNE_COMPARE(comp.rows(), 4);
        MNE_COMPARE(comp.cols(), 160);
    }

    void firstComponent_maximizesGeneralizedSnr()
    {
        SyntheticXdawnData synth = makeSyntheticEpochs();
        Xdawn res = Xdawn::fit(synth.epochs, 1, 4);
        MNE_VERIFY(res.bValid);

        const VectorXd firstFilter = res.matFilters.col(0);
        const VectorXd secondFilter = res.matFilters.col(1);

        const double firstScore = rayleighQuotient(firstFilter, res.matSignalCov, res.matNoiseCov);
        const double secondScore = rayleighQuotient(secondFilter, res.matSignalCov, res.matNoiseCov);

        double meanRawScore = 0.0;
        for (int ch = 0; ch < res.matFilters.rows(); ++ch) {
            VectorXd sensorAxis = VectorXd::Zero(res.matFilters.rows());
            sensorAxis(ch) = 1.0;
            meanRawScore += rayleighQuotient(sensorAxis, res.matSignalCov, res.matNoiseCov);
        }
        meanRawScore /= static_cast<double>(res.matFilters.rows());

        MNE_VERIFY2(firstScore >= secondScore,
                    std::format("First xDAWN filter score ({}) should be >= second filter score ({}).", firstScore, secondScore));
        MNE_VERIFY2(firstScore > meanRawScore,
                    std::format("First xDAWN filter score ({}) did not exceed mean raw-channel score ({}).", firstScore, meanRawScore));
    }

    void fit_missingTarget_returnsInvalid()
    {
        SyntheticXdawnData synth = makeSyntheticEpochs();
        Xdawn res = Xdawn::fit(synth.epochs, 99, 2);

        MNE_VERIFY(!res.bValid);
        MNE_VERIFY(res.matFilters.size() == 0);

        // No epochs, only rejected ones, empty or mismatched epochs are refused too
        MNE_VERIFY(!Xdawn::fit({}, 1, 2).bValid);
        std::vector<EpochData> rejected = synth.epochs;
        for (EpochData& ep : rejected)
            ep.bReject = true;
        MNE_VERIFY(!Xdawn::fit(rejected, 1, 2).bValid);
        std::vector<EpochData> empty(1);
        MNE_VERIFY(!Xdawn::fit(empty, 0, 2).bValid);
        std::vector<EpochData> mismatched = synth.epochs;
        mismatched.back().data.conservativeResize(mismatched.back().data.rows() - 1, Eigen::NoChange);
        MNE_VERIFY(!Xdawn::fit(mismatched, 1, 2).bValid);

        // An invalid result passes epochs through denoising and yields no components
        const MatrixXd& epoch = synth.epochs.front().data;
        MNE_COMPARE(res.denoise(epoch), epoch);
        MNE_COMPARE(res.apply(epoch).size(), Index(0));

        // A valid one refuses other channel counts and clamps the number of components
        const Xdawn fitted = Xdawn::fit(synth.epochs, 1, 2);
        MNE_VERIFY(fitted.bValid);
        const MatrixXd fewer = epoch.topRows(epoch.rows() - 1);
        MNE_COMPARE(fitted.apply(fewer).size(), Index(0));
        MNE_COMPARE(fitted.denoise(fewer).size(), Index(0));
        MNE_COMPARE(fitted.denoise(epoch, 0), fitted.denoise(epoch, 99));
        MNE_COMPARE(fitted.denoiseEpochs(synth.epochs, 1).front().data, fitted.denoise(epoch, 1));
    }
};

MNE_TEST_MAIN(TestDspXdawn, MNE_TEST(fit_resultDimensions), MNE_TEST(apply_componentDimensions), MNE_TEST(firstComponent_maximizesGeneralizedSnr), MNE_TEST(fit_missingTarget_returnsInvalid))
