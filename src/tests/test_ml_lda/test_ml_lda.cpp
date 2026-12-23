//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_ml_lda.cpp
 * @author   MNE-CPP Authors <info@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Independent two-dimensional batch oracle and streaming checks for shrinkage LDA.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/allocation_counter.h"
#include "../common/mne_test.h"
#include <mne/ml/decoding/adaptive_lda_p.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace
{
using mne::detail::AdaptiveLDA;
using Features = std::array<double, 2>;
using Scores = std::array<double, 3>;

struct Point
{
    Features x;
    int label;
    double weight = 1.0;
};

const std::vector<Point> calibration{{{-5, -1}, 0}, {{1, 2}, 1}, {{-4, 0}, 0}, {{-3, 1}, 0}, {{-3, -1}, 0}, {{5, -2}, 2}, {{-2, 1}, 0}, {{3, 4}, 1}, {{-3, 0}, 0}, {{-4, 1}, 0}};

bool calibrate(AdaptiveLDA& model, const std::vector<Point>& points, double shrinkage = 0.25)
{
    std::vector<AdaptiveLDA::Trial> trials;
    std::vector<int> labels;
    for (const auto& point : points) {
        trials.push_back({static_cast<std::int64_t>(trials.size()), point.x});
        labels.push_back(point.label);
    }
    return model.fit(trials, labels, 3, shrinkage);
}

// Two passes over the original observations, then an analytic 2x2 inverse and Mahalanobis distances.
Scores batch_scores(const std::vector<Point>& points, Features query, double shrinkage = 0.25)
{
    Scores mass{};
    std::array<Features, 3> means{};
    double total = 0.0;
    for (const auto& point : points) {
        const auto k = static_cast<std::size_t>(point.label);
        mass[k] += point.weight;
        total += point.weight;
        means[k][0] += point.weight * point.x[0];
        means[k][1] += point.weight * point.x[1];
    }
    for (std::size_t k = 0; k < means.size(); ++k) {
        means[k][0] /= mass[k];
        means[k][1] /= mass[k];
    }
    double xx = 0.0, xy = 0.0, yy = 0.0;
    for (const auto& point : points) {
        const auto& mean = means[static_cast<std::size_t>(point.label)];
        const double x = point.x[0] - mean[0];
        const double y = point.x[1] - mean[1];
        xx += point.weight * x * x / total;
        xy += point.weight * x * y / total;
        yy += point.weight * y * y / total;
    }
    const double a = xx + 0.5 * shrinkage * (yy - xx);
    const double b = xy * (1.0 - shrinkage);
    const double d = yy + 0.5 * shrinkage * (xx - yy);
    Scores result{};
    for (std::size_t k = 0; k < means.size(); ++k) {
        const double x = query[0] - means[k][0];
        const double y = query[1] - means[k][1];
        result[k] = -0.5 * (d * x * x - 2 * b * x * y + a * y * y) / (a * d - b * b);
    }
    const double base = result[0];
    for (double& score : result) {
        score -= base;
    }
    return result;
}

void check_prediction(const AdaptiveLDA& model, const std::vector<Point>& points, Features query, double shrinkage = 0.25)
{
    Scores scores{};
    const auto expected = batch_scores(points, query, shrinkage);
    const auto winner = std::max_element(expected.begin(), expected.end()) - expected.begin();
    MNE_COMPARE(model.predict({1000, query}, scores), static_cast<int>(winner));
    for (std::size_t k = 0; k < scores.size(); ++k) {
        MNE_VERIFY(std::abs(scores[k] - expected[k]) < 1e-10 * (1.0 + std::abs(expected[k])));
    }
}
} // namespace

class TestMLLDA
{
public:
    void imbalancedBatch()
    {
        AdaptiveLDA model;
        for (double shrinkage : {0.25, 1.0}) {
            MNE_VERIFY(calibrate(model, calibration, shrinkage));
            for (const auto& point : calibration) {
                check_prediction(model, calibration, point.x, shrinkage);
            }
            check_prediction(model, calibration, {0.25, -0.75}, shrinkage);
        }
        auto collinear = calibration;
        for (auto& point : collinear) {
            point.x[1] = 2 * point.x[0];
        }
        MNE_VERIFY(calibrate(model, collinear));
        check_prediction(model, collinear, {2.5, 5.0});
    }

    void frozenScoring()
    {
        AdaptiveLDA model;
        MNE_VERIFY(calibrate(model, calibration));
        const Features query{4.0, -1.0};
        Scores initial{}, current{};
        MNE_COMPARE(model.predict({10, query}, initial), 2);
        mne_test::install_malloc_hook();
        mne_test::AllocationScope counter;
        bool stable = true;
        for (int i = 0; i < 100; ++i) {
            stable &= model.predict({11 + i, query}, current) == 2 && current == initial;
        }
        const auto allocations = counter.stop();
        MNE_VERIFY(stable);
        MNE_VERIFY(allocations == 0);
    }

    void invalidCalibrationAndPrediction()
    {
        AdaptiveLDA model;
        const Features query{1, 1};
        Scores scores{};
        MNE_COMPARE(model.predict({0, query}, scores), -1);
        MNE_VERIFY(calibrate(model, calibration));
        for (double shrinkage : {0.0, -0.1, 1.01, std::numeric_limits<double>::quiet_NaN()}) {
            MNE_VERIFY(!calibrate(model, calibration, shrinkage));
        }
        auto bad = calibration;
        for (int invalid : {-1, 3, 0}) {
            bad[5].label = invalid;
            MNE_VERIFY(!calibrate(model, bad));
        }
        bad = calibration;
        for (auto& point : bad) {
            point.x = query;
        }
        MNE_VERIFY(!calibrate(model, bad));
        bad = calibration;
        for (double value : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
            bad[2].x[1] = value;
            MNE_VERIFY(!calibrate(model, bad));
            MNE_COMPARE(model.predict({15, bad[2].x}, scores), -1);
        }
        const AdaptiveLDA::Trial trials[]{{1, query}, {2, query}, {2, calibration[0].x}, {3, calibration[1].x}};
        const int labels[]{0, 1, 2, 0};
        MNE_VERIFY(!model.fit(trials, labels, 3));
        MNE_VERIFY(!model.fit(trials, {}, 3));
        MNE_VERIFY(!model.fit({}, {}, 3));
        MNE_COMPARE(model.predict({15, query, false}, scores), -1);
        MNE_COMPARE(model.predict({-1, query}, scores), -1);
        MNE_COMPARE(model.predict({15, {}}, scores), -1);
        MNE_COMPARE(model.predict({15, query}, {}), -1);
        check_prediction(model, calibration, query);
    }
};

MNE_TEST_MAIN(TestMLLDA, MNE_TEST(imbalancedBatch), MNE_TEST(frozenScoring), MNE_TEST(invalidCalibrationAndPrediction))
