//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_ml_lda.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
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

bool calibrate(AdaptiveLDA& model, const std::vector<Point>& points, double shrinkage = 0.25, double forgetting = 1.0)
{
    std::vector<AdaptiveLDA::Trial> trials;
    std::vector<int> labels;
    for (const auto& point : points) {
        trials.push_back({static_cast<std::int64_t>(trials.size()), point.x});
        labels.push_back(point.label);
    }
    return model.fit(trials, labels, 3, shrinkage, forgetting);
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
        const auto frozen = model.discriminant();
        MNE_VERIFY(calibrate(model, calibration, 1.0));
        mne_test::install_malloc_hook();
        mne_test::AllocationScope counter;
        bool stable = true;
        for (int i = 0; i < 100; ++i) {
            stable &= frozen.predict({11 + i, query}, current) == 2 && current == initial;
            stable &= model.predict({11 + i, query}, current) >= 0 && current != initial;
        }
        const auto allocations = counter.stop();
        MNE_VERIFY(stable);
        MNE_VERIFY(allocations == 0);
    }

    void weightedDrift()
    {
        const std::array<Features, 3> centres{{{-3, 0}, {2, 3}, {5, -2}}};
        for (double forgetting : {1.0, 0.7}) {
            auto history = calibration;
            AdaptiveLDA model;
            MNE_VERIFY(calibrate(model, history, 0.25, forgetting));
            const auto frozen = model;
            Scores scores{};
            for (int i = 0; i < 48; ++i) {
                const int label = i % 3;
                auto x = centres[static_cast<std::size_t>(label)];
                x[0] += 0.15 * i;
                x[1] += 0.1 * (i % 5 - 2);
                const AdaptiveLDA::Trial trial{10 + i, x};
                Scores before{};
                const int prediction = model.predict(trial, before);
                MNE_COMPARE(model.predictForUpdate(trial, scores), prediction);
                MNE_VERIFY(scores == before);
                check_prediction(model, history, x);
                MNE_VERIFY(model.learn(trial.sample, label));
                for (auto& point : history) {
                    if (point.label == label) {
                        point.weight *= forgetting;
                    }
                }
                history.push_back({x, label});
                check_prediction(model, history, {3.75, 0.0});
            }
            const Features probe{3.75, 0.0};
            MNE_COMPARE(frozen.predict({100, probe}, scores), 2);
            if (forgetting < 1.0) {
                MNE_COMPARE(model.predict({100, probe}, scores), 0);
            }
        }
    }

    void delayedLabelsAndReplay()
    {
        AdaptiveLDA model;
        MNE_VERIFY(calibrate(model, calibration, 0.25, 0.5));
        Scores scores{}, firstRun{};
        const Features probe{0, 1};
        for (int replay = 0; replay < 2; ++replay) {
            check_prediction(model, calibration, probe);
            Features data{-4, 0};
            MNE_VERIFY(!model.learn(10, 2));
            MNE_COMPARE(model.predictForUpdate({10, data}, scores), 0);
            MNE_VERIFY(!model.learn(10, -1));
            MNE_VERIFY(!model.learn(10, 3));
            data = {6, -3};
            MNE_COMPARE(model.predictForUpdate({10, data}, scores), -1);
            MNE_COMPARE(model.predictForUpdate({11, data}, scores), 2);
            MNE_VERIFY(model.predictForUpdate({12, probe}, scores) >= 0);
            MNE_VERIFY(model.discard(12));
            MNE_VERIFY(!model.learn(12, 1));
            MNE_COMPARE(model.predictForUpdate({12, probe}, scores), -1);
            check_prediction(model, calibration, probe);
            MNE_VERIFY(model.learn(11, 2));
            MNE_VERIFY(!model.learn(11, 0));
            const auto checkpoint = model;
            auto reference = calibration;
            reference[5].weight = 0.5;
            reference.push_back({data, 2});
            check_prediction(model, reference, probe);

            // Confirm the earlier misclassification after its input buffer has been reused.
            MNE_VERIFY(model.learn(10, 2));
            MNE_VERIFY(!model.learn(10, 2));
            auto both = calibration;
            both[5].weight = 0.25;
            both.push_back({data, 2, 0.5});
            both.push_back({{-4, 0}, 2});
            check_prediction(model, both, probe);
            MNE_VERIFY(model.predict({13, probe}, scores) >= 0);
            if (replay == 0) {
                firstRun = scores;
            }
            MNE_VERIFY(scores == firstRun);
            model = checkpoint;
            check_prediction(model, reference, probe);
            MNE_VERIFY(model.learn(10, 2));
            MNE_VERIFY(model.predictForUpdate({13, probe}, scores) >= 0);
            MNE_VERIFY(scores == firstRun);
            model.reset();
            MNE_VERIFY(!model.learn(13, 1));
        }
    }

    void binaryRecalibration()
    {
        AdaptiveLDA model;
        MNE_VERIFY(calibrate(model, calibration));
        Scores oldScores{};
        MNE_VERIFY(model.predictForUpdate({10, calibration.front().x}, oldScores) >= 0);

        // One feature, equal priors, class means offset +/- 2 and pooled ML variance 1.
        constexpr double offset = 1e10;
        const double x[][1]{{offset - 3}, {offset - 1}, {offset + 1}, {offset + 3}, {offset}};
        const AdaptiveLDA::Trial trials[]{{0, x[0]}, {1, x[1]}, {2, x[2]}, {3, x[3]}};
        const int labels[]{0, 0, 1, 1};
        MNE_VERIFY(model.fit(trials, labels, 2));
        MNE_VERIFY(!model.learn(10, 1));
        std::array<double, 2> scores{};
        MNE_COMPARE(model.predict({4, x[4]}, scores), 0);
        MNE_COMPARE(scores[1], 0.0);
        MNE_COMPARE(model.predictForUpdate({5, x[2]}, scores), 1);
        MNE_COMPARE(scores[1], 4.0);
        MNE_VERIFY(model.learn(5, 0));
        model.reset();
        MNE_COMPARE(model.predict({5, x[2]}, scores), 1);
        MNE_COMPARE(scores[1], 4.0);
    }

    void failedUpdatesAreAtomic()
    {
        AdaptiveLDA model;
        MNE_VERIFY(calibrate(model, calibration));
        const Features query{0, 1};
        const Features bad{0, std::numeric_limits<double>::quiet_NaN()};
        const Features extreme{1e200, 0};
        Scores scores{};
        MNE_COMPARE(model.predictForUpdate({9, query}, scores), -1);
        MNE_COMPARE(model.predictForUpdate({10, query, false}, scores), -1);
        MNE_COMPARE(model.predictForUpdate({10, bad}, scores), -1);
        MNE_VERIFY(!model.learn(10, 0));
        MNE_VERIFY(model.predict({10, query}, scores) >= 0);
        MNE_VERIFY(!model.learn(10, 0));
        MNE_VERIFY(model.predictForUpdate({10, extreme}, scores) >= 0);
        MNE_VERIFY(!model.learn(10, 0));
        MNE_VERIFY(model.discard(10));
        check_prediction(model, calibration, query);
        MNE_VERIFY(model.predictForUpdate({11, query}, scores) >= 0);
        for (double forgetting : {0.0, -0.5, 1.01, std::numeric_limits<double>::quiet_NaN()}) {
            MNE_VERIFY(!calibrate(model, calibration, 0.25, forgetting));
        }
        MNE_VERIFY(model.learn(11, 1));
        auto reference = calibration;
        reference.push_back({query, 1});
        check_prediction(model, reference, query);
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

MNE_TEST_MAIN(TestMLLDA, MNE_TEST(imbalancedBatch), MNE_TEST(frozenScoring), MNE_TEST(weightedDrift), MNE_TEST(delayedLabelsAndReplay), MNE_TEST(binaryRecalibration), MNE_TEST(failedUpdatesAreAtomic), MNE_TEST(invalidCalibrationAndPrediction))
