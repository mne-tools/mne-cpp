//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_engine_covariance_stream.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.10
 * @date     March, 2026
 * @brief    Unit tests for CovarianceStream.
 */


#include "../common/mne_test.h"
#include <cmath>
#include <limits>
#include <memory>

#include <mne/engine/nodes/covariance_stream.h>
#include <mne/core/channel_info.h>
#include <mne/io/fiff/fiff_constants.h>
#include <format>
#include <optional>

using namespace mne;
using namespace Eigen;

namespace
{

std::shared_ptr<Info> makeSyntheticInfo(double sfreq = 0.0)
{
    std::shared_ptr<Info> info(new Info);
    info->sfreq = sfreq;

    for (int i = 0; i < 2; ++i) {
        ChannelInfo ch;
        ch.kind = FIFFV_EEG_CH;
        ch.unit = FIFF_UNIT_V;
        ch.ch_name = std::format("EEG{:03}", i + 1);
        ch.range = 1.0f;
        ch.cal = 1.0f;
        ch.chpos.coil_type = FIFFV_COIL_EEG;
        ch.chpos.r0 << 0.01f * (i + 1), 0.0f, 0.02f;
        info->chs.push_back(ch);
        info->ch_names.push_back(ch.ch_name);
    }

    info->nchan = static_cast<int>(info->chs.size());
    return info;
}

MatrixXd wave(Index samples)
{
    MatrixXd data(2, samples);
    for (Index t = 0; t < samples; ++t) {
        data(0, t) = std::sin(0.7 * static_cast<double>(t));
        data(1, t) = 0.3 * static_cast<double>(t) - std::cos(1.3 * static_cast<double>(t));
    }
    return data;
}

}

class TestEngineCovarianceStream
{
public:
    void returnsNothingUntilTwoSamples()
    {
        CovarianceStream cov(*makeSyntheticInfo());
        MNE_VERIFY(!cov.covariance());
        cov.update(MatrixXd::Ones(2, 1));
        MNE_VERIFY(!cov.covariance());
    }

    void computesTheSampleCovariance()
    {
        CovarianceStream cov(*makeSyntheticInfo());

        MatrixXd block(2, 3);
        block << 1.0, 2.0, 3.0,
            2.0, 4.0, 6.0;
        cov.update(block);

        const std::optional<Covariance> result = cov.covariance();
        MNE_VERIFY(result);
        MNE_COMPARE(result->dim, 2);
        MNE_COMPARE(result->nfree, 2);
        MNE_VERIFY(result->names == (StringList{"EEG001", "EEG002"}));

        // numpy.cov of the block, as mne.compute_raw_covariance: not regularized
        MNE_VERIFY((result->data - (Matrix2d() << 1.0, 2.0, 2.0, 4.0).finished()).cwiseAbs().maxCoeff() < 1e-12);
    }

    void blocksGiveTheCovarianceOfTheirConcatenation_data()
    {
        mne::test::add_column<double>("halfLife");
        mne::test::new_row("all samples") << std::numeric_limits<double>::infinity();
        mne::test::new_row("half-life 4 samples") << 4.0;
    }

    void blocksGiveTheCovarianceOfTheirConcatenation()
    {
        MNE_FETCH(double, halfLife);
        const MatrixXd all = wave(12);
        CovarianceStream whole(*makeSyntheticInfo(1.0), halfLife);
        whole.update(all);
        const Covariance expected = whole.covariance().value();

        CovarianceStream blocks(*makeSyntheticInfo(1.0), halfLife);
        blocks.update(all.leftCols(5));
        blocks.update(all.middleCols(5, 4));
        blocks.update(all.rightCols(3));
        const Covariance result = blocks.covariance().value();
        MNE_COMPARE(result.nfree, expected.nfree);
        MNE_VERIFY((result.data - expected.data).cwiseAbs().maxCoeff() < 1e-12 * expected.data.cwiseAbs().maxCoeff());
    }

    void forgettingWeighsSamplesByTheirAge()
    {
        // Half-life 0.05 s at 100 Hz: a sample five samples older counts half as much
        const MatrixXd all = wave(40);
        CovarianceStream cov(*makeSyntheticInfo(100.0), 0.05);
        cov.update(all.leftCols(17));
        cov.update(all.rightCols(23));
        const Covariance result = cov.covariance().value();

        // numpy.cov(all, aweights=w) with w = 0.5 ** (age / 5)
        VectorXd w(all.cols());
        for (Index t = 0; t < all.cols(); ++t) {
            w(t) = std::pow(0.5, static_cast<double>(all.cols() - 1 - t) / 5.0);
        }
        const double v1 = w.sum();
        const double v2 = w.squaredNorm();
        const MatrixXd centred = all.colwise() - all * w / v1;
        const MatrixXd expected = centred * w.asDiagonal() * centred.transpose() / (v1 - v2 / v1);
        MNE_VERIFY((result.data - expected).cwiseAbs().maxCoeff() < 1e-12 * expected.cwiseAbs().maxCoeff());
        MNE_COMPARE(result.nfree, static_cast<int>(std::lround(v1 * v1 / v2)) - 1);
    }

    void followsAChangeInTheNoise()
    {
        // Unit variance for 10 s, then variance 9: a 0.1 s half-life has forgotten the first part after 1 s
        const double sfreq = 1000.0;
        CovarianceStream tracking(*makeSyntheticInfo(sfreq), 0.1);
        CovarianceStream everything(*makeSyntheticInfo(sfreq));
        for (int second = 0; second < 11; ++second) {
            MatrixXd block = MatrixXd::Zero(2, 1000);
            for (Index t = 0; t < block.cols(); ++t) {
                // Deterministic, uncorrelated, zero mean and unit variance per channel
                block(0, t) = std::sqrt(2.0) * std::sin(2.1 * static_cast<double>(t));
                block(1, t) = std::sqrt(2.0) * std::cos(2.9 * static_cast<double>(t));
            }
            if (second == 10) {
                block *= 3.0;
            }
            tracking.update(block);
            everything.update(block);
        }
        const double variance = tracking.covariance().value().data(0, 0);
        const double average = everything.covariance().value().data(0, 0);
        MNE_VERIFY2(std::fabs(variance - 9.0) < 0.1, std::format("{}", variance));
        MNE_VERIFY2(average < 2.0, std::format("{}", average));
    }

    void keepsPrecisionWithALargeOffset()
    {
        // 1 nV noise on a 10 mV offset; summing raw outer products loses it to cancellation
        MatrixXd block = wave(1000) * 1e-9;
        block.array() += 1e-2;
        CovarianceStream cov(*makeSyntheticInfo());
        for (Index start = 0; start < block.cols(); start += 100) {
            cov.update(block.middleCols(start, 100));
        }
        const MatrixXd centred = block.colwise() - block.rowwise().mean();
        const MatrixXd raw = centred * centred.transpose() / static_cast<double>(block.cols() - 1);
        const double expected = raw(0, 1);
        const double result = cov.covariance().value().data(0, 1);
        MNE_VERIFY2(std::fabs(result - expected) < 1e-6 * std::fabs(expected), std::format("{} vs {}", result, expected));
    }

    void resetStartsOver()
    {
        CovarianceStream cov(*makeSyntheticInfo());
        cov.update(wave(10));
        MNE_VERIFY(cov.covariance());
        cov.reset();
        MNE_VERIFY(!cov.covariance());
        cov.update(MatrixXd::Ones(2, 1));
        MNE_VERIFY(!cov.covariance());
    }

    void needsMeasurementInfo()
    {
        CovarianceStream cov{Info()};
        cov.update(MatrixXd::Ones(2, 10));
        MNE_VERIFY(!cov.covariance());
    }
};

MNE_TEST_MAIN(TestEngineCovarianceStream, MNE_TEST(returnsNothingUntilTwoSamples), MNE_TEST(computesTheSampleCovariance), MNE_TEST_DATA(blocksGiveTheCovarianceOfTheirConcatenation), MNE_TEST(forgettingWeighsSamplesByTheirAge), MNE_TEST(followsAChangeInTheNoise), MNE_TEST(keepsPrecisionWithALargeOffset), MNE_TEST(resetStartsOver), MNE_TEST(needsMeasurementInfo))
