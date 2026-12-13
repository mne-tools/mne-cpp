//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_bad_channels_lof.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Tests for LOF-based bad channel detection.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/dsp/artifacts/bad_channels_lof.h>
#include <mne/base/string_utils.h>
#include <mne/core/info.h>
#include <mne/core/channel_info.h>
#include <mne/io/fiff/fiff_constants.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <random>
#include <format>
#include <string>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * @brief Tests for LOF bad channel detection.
 */
class TestDspBadChannelsLof
{
private:
    static Info makeTestInfo(int nCh)
    {
        Info info;
        info.nchan = nCh;
        info.sfreq = 1000.0;

        for (int i = 0; i < nCh; ++i) {
            ChannelInfo ch;
            ch.scanNo = i + 1;
            ch.logNo = i + 1;
            ch.kind = FIFFV_EEG_CH;
            ch.ch_name = std::format("EEG{}", i + 1);
            ch.range = 1.0f;
            ch.cal = 1.0f;
            ch.unit = 107;
            ch.unit_mul = 0;
            ch.coord_frame = 0;
            info.chs.push_back(ch);
            info.ch_names.push_back(ch.ch_name);
        }

        return info;
    }

public:
    void initTestCase()
    {
    }

    void testLofScoresNormalData()
    {
        // All points similar → LOF ≈ 1
        std::mt19937 gen(42);
        std::normal_distribution<> dist(0.0, 1.0);

        MatrixXd features(20, 3);
        for (int i = 0; i < 20; ++i) {
            for (int j = 0; j < 3; ++j) {
                features(i, j) = dist(gen);
            }
        }

        VectorXd lof = compute_lof_scores(features, 5);

        MNE_COMPARE(lof.size(), static_cast<Eigen::Index>(20));

        // All scores should be close to 1 for uniform data
        for (int i = 0; i < 20; ++i) {
            MNE_VERIFY2(lof(i) > 0.5 && lof(i) < 3.0,
                        std::format("LOF({})={}, expected near 1", i, lof(i)));
        }
    }

    void testLofScoresDetectsOutlier()
    {
        // Create cluster of normal points + one outlier
        MatrixXd features(21, 2);
        std::mt19937 gen(42);
        std::normal_distribution<> dist(0.0, 0.5);

        for (int i = 0; i < 20; ++i) {
            features(i, 0) = dist(gen);
            features(i, 1) = dist(gen);
        }
        // Outlier far from cluster
        features(20, 0) = 20.0;
        features(20, 1) = 20.0;

        VectorXd lof = compute_lof_scores(features, 5);

        // Outlier should have highest LOF score
        int maxIdx = 0;
        for (int i = 1; i < 21; ++i) {
            if (lof(i) > lof(maxIdx))
                maxIdx = i;
        }
        MNE_COMPARE(maxIdx, 20);
        MNE_VERIFY2(lof(20) > 2.0,
                    std::format("Outlier LOF={}, expected > 2", lof(20)));
    }

    void testFindBadChannelsWithOutlier()
    {
        int nCh = 20;
        Info info = makeTestInfo(nCh);

        std::mt19937 gen(42);
        std::normal_distribution<> dist(0.0, 1.0);

        MatrixXd data(nCh, 1000);
        for (int i = 0; i < nCh; ++i) {
            for (int j = 0; j < 1000; ++j) {
                data(i, j) = dist(gen);
            }
        }

        // Make channel 5 an outlier: huge amplitude
        data.row(5) *= 100.0;

        BadChannelsLOFParams params;
        params.iNNeighbors = 5;
        params.dThreshold = 2.0;

        Expected<StringList> bads = find_bad_channels_lof(data, info, params);
        MNE_VERIFY(bads.has_value());
        MNE_VERIFY2(std::ranges::contains(*bads, "EEG6"),
                    std::format("Expected EEG6 in bads, got: {}", mne::join(*bads, ", ")));

        // A bad channel of the info is left out of the factors
        info.bads = {"EEG6"};
        VectorXd scores;
        bads = find_bad_channels_lof(data, info, params, &scores);
        MNE_VERIFY(bads.has_value() && !std::ranges::contains(*bads, "EEG6"));
        MNE_COMPARE(scores.size(), static_cast<Index>(nCh - 1));
        MNE_VERIFY((scores.array() < 0.0).all());
    }

    void testCleanDataNoBads()
    {
        int nCh = 15;
        Info info = makeTestInfo(nCh);

        std::mt19937 gen(42);
        std::normal_distribution<> dist(0.0, 1.0);

        MatrixXd data(nCh, 1000);
        for (int i = 0; i < nCh; ++i) {
            for (int j = 0; j < 1000; ++j) {
                data(i, j) = dist(gen);
            }
        }

        BadChannelsLOFParams params;
        params.iNNeighbors = 5;
        params.dThreshold = 3.0; // High threshold

        Expected<StringList> bads = find_bad_channels_lof(data, info, params);
        // With uniform data and high threshold, should find few/no bads
        MNE_VERIFY2(bads.has_value() && bads->size() <= 2,
                    std::format("Too many false positives: {}", bads ? bads->size() : 0));
    }

    void testPicksOfOneType()
    {
        // Three EEG channels and three magnetometers: the picks must be of one channel type
        Info info = makeTestInfo(6);
        for (int i = 3; i < 6; ++i) {
            info.chs[static_cast<std::size_t>(i)].kind = FIFFV_MEG_CH;
            info.chs[static_cast<std::size_t>(i)].unit = FIFF_UNIT_T;
        }
        const MatrixXd data = MatrixXd::Random(6, 500);
        BadChannelsLOFParams params;
        MNE_VERIFY(!find_bad_channels_lof(data, info, params).has_value()); // "data": EEG and magnetometers
        params.picks = {"eeg"};
        VectorXd scores;
        Expected<StringList> bads = find_bad_channels_lof(data, info, params, &scores);
        MNE_VERIFY(bads.has_value());
        MNE_COMPARE(scores.size(), Index(3));
        for (const std::string& name : *bads) {
            MNE_VERIFY2(name.starts_with("EEG"), std::format("EEG picks returned {}", name));
        }
        params.picks = {"EEG1"};
        MNE_VERIFY(!find_bad_channels_lof(data, info, params).has_value()); // one channel
        MNE_VERIFY(!find_bad_channels_lof(data.topRows(5), info).has_value());
    }

    void testLocalOutlierFactorInFloat()
    {
        // An embedded target scores float features in float, close to the double scores
        MatrixXd features = MatrixXd::Random(30, 3);
        features.row(7) *= 25.0;
        const VectorXd scores = compute_lof_scores(features, 5);
        const VectorXf scoresF = local_outlier_factor(features.cast<float>().eval(), 5);
        MNE_VERIFY((scoresF.cast<double>() - scores).cwiseAbs().maxCoeff() < 1e-4);
        Index worst = 0;
        scoresF.maxCoeff(&worst);
        MNE_COMPARE(worst, Index(7));
        // As scikit-learn, at most n_samples - 1 neighbours; one sample has no neighbour
        MNE_VERIFY(local_outlier_factor(features, 30) == local_outlier_factor(features, 29));
        MNE_VERIFY(local_outlier_factor(features.topRows(1), 5).isOnes());
    }

    void cleanupTestCase()
    {
    }
};

//=============================================================================================================

MNE_TEST_MAIN(TestDspBadChannelsLof, MNE_TEST(testLofScoresNormalData), MNE_TEST(testLofScoresDetectsOutlier), MNE_TEST(testFindBadChannelsWithOutlier), MNE_TEST(testCleanDataNoBads), MNE_TEST(testPicksOfOneType), MNE_TEST(testLocalOutlierFactorInFloat))
