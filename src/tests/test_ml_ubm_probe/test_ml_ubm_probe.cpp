//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_ml_ubm_probe.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Synthetic embedding tests for the linear probe, independent of encoder weights and runtimes.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/allocation_counter.h"
#include "../common/mne_test.h"
#include <mne/ml/decoding/universal_brain_probe_p.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace
{
using Probe = mne::detail::UniversalBrainProbe;
using Point = std::array<double, 2>;
using Scores = std::array<double, 4>;
const Probe::Features features{"synthetic-meg", "meg", "synthetic", "none (synthetic)", "", "", "mean-v1", 2};
constexpr std::array ids{41, 7, 103, 17};
constexpr Point training[]{{0, 0}, {5, 1}, {1, 6}, {7, 5}, {2, 2}, {7, 1}, {1, 10}, {9, 7}, {-1, 1}, {6, 0}, {3, 8}, {5, 6}};
constexpr Point heldOut[]{{1.25, 1}, {7, 2}, {1.25, 6.5}, {8, 5}, {1, 2}};
constexpr std::int64_t firstSample = 9007199254740993LL;
constexpr auto trainingEnd = firstSample + 12 * 100;

std::vector<Probe::Event> events(std::span<const Point> points, std::int64_t begin = firstSample)
{
    std::vector<Probe::Event> result;
    for (const auto& point : points) {
        result.push_back({begin, begin + 100, ids[result.size() % ids.size()], {begin + 15, point}});
        begin += 100;
    }
    return result;
}
} // namespace

class TestMLUBMProbe
{
public:
    void syntheticDecoding()
    {
        // NumPy 2.5.5 batch oracle, independent of the online scatter and triangular solves:
        // x = np.asarray(training).reshape(3,4,2); m = x.mean(0); r = (x-m).reshape(-1,2)
        // c = r.T@r/len(r); s = .75*c + .25*np.eye(2)*np.trace(c)/2; d = np.asarray(heldOut)[:,None,:]-m
        // a = -.5*np.einsum('nki,ij,nkj->nk', d, np.linalg.inv(s), d); print(a-a[:,:1])
        constexpr Scores expected[]{{0, -8.430094902651406, -22.38450249486351, -18.968789746600137},
                                    {0, 14.951178945308682, -17.082477252714995, 8.386654926132477},
                                    {0, -15.429801389296546, 12.717346639272085, 0.7905293024165907},
                                    {0, 15.420800313080916, 1.8761373642500772, 23.297133352900893},
                                    {0, -10.774679581254283, -15.955385970061638, -16.409353292241466}};
        const auto probe = Probe::fit(features, ids, events(training), 0.25);
        MNE_VERIFY(probe);
        MNE_VERIFY(std::ranges::equal(probe->conditionIds(), ids));
        auto test = events(heldOut, trainingEnd);
        test.back().conditionId = 17;
        const auto result = probe->evaluate(features, test);
        MNE_VERIFY(result);
        MNE_COMPARE(result->accuracy, 0.8);
        MNE_COMPARE(result->decisions.size(), test.size());
        for (std::size_t i = 0; i < test.size(); ++i) {
            const auto& decision = result->decisions[i];
            MNE_COMPARE(decision.sample, test[i].trial.sample);
            MNE_COMPARE(decision.actual, test[i].conditionId);
            MNE_COMPARE(decision.predicted, ids[i % ids.size()]);
            for (std::size_t k = 0; k < ids.size(); ++k) {
                MNE_VERIFY(std::abs(decision.scores[k] - expected[i][k]) < 1e-11);
            }
        }
    }

    void streamingScores()
    {
        constexpr std::array reordered{103, 17, 41, 7};
        const auto probe = Probe::fit(features, reordered, events(training), 0.25);
        MNE_VERIFY(probe);
        Scores scores{};
        mne_test::install_malloc_hook();
        mne_test::AllocationScope counter;
        const auto prediction = probe->predict(features, {0, heldOut[1]}, scores);
        const auto allocations = counter.stop();
        MNE_VERIFY(allocations == 0);
        MNE_VERIFY(prediction == 7);
        MNE_COMPARE(scores[0], 0.0);
        MNE_VERIFY(std::abs(scores[3] - (14.951178945308682 + 17.082477252714995)) < 1e-11);
    }

    void splitAndIdentity()
    {
        const auto probe = Probe::fit(features, ids, events(training));
        MNE_VERIFY(probe);
        auto test = events(heldOut, trainingEnd);
        MNE_VERIFY(!probe->evaluate(features, {}));
        --test.front().begin; // A held-out anchor after the split, but one shared sample of encoder context.
        MNE_VERIFY(!probe->evaluate(features, test));
        ++test.front().begin;
        std::swap(test[1], test[2]);
        MNE_VERIFY(!probe->evaluate(features, test));
        std::swap(test[1], test[2]);
        --test[1].begin;
        MNE_VERIFY(!probe->evaluate(features, test));
        ++test[1].begin;
        test[1].conditionId = 1; // A class index is not a condition ID.
        MNE_VERIFY(!probe->evaluate(features, test));
        Scores scores{};
        for (auto field : {&Probe::Features::modelId, &Probe::Features::modality, &Probe::Features::featureId,
                           &Probe::Features::weights, &Probe::Features::weightsLicence, &Probe::Features::weightsSha256, &Probe::Features::attribution}) {
            auto other = features;
            other.*field += "-other";
            MNE_VERIFY(!probe->predict(other, test[0].trial, scores));
        }
        auto other = features;
        ++other.dimensions;
        MNE_VERIFY(!probe->predict(other, test[0].trial, scores));
        MNE_VERIFY(!probe->predict(features, test[0].trial, std::span(scores).first(3)));
        MNE_VERIFY(!probe->predict(features, {0, heldOut[0], false}, scores));
        const Point nan{0, std::numeric_limits<double>::quiet_NaN()};
        MNE_VERIFY(!probe->predict(features, {0, nan}, scores));
    }

    void invalidTraining()
    {
        auto train = events(training);
        MNE_VERIFY(!Probe::fit(features, ids, train, 0.0));
        MNE_VERIFY(!Probe::fit(features, std::array{41, 7, 103, 17, 17}, train));
        MNE_VERIFY(!Probe::fit(features, std::array{41, 7, 103, 17, 9}, train));
        auto invalid = features;
        invalid.weightsLicence.clear();
        MNE_VERIFY(!Probe::fit(invalid, ids, train));
        invalid = features;
        invalid.modality = "fmri";
        MNE_VERIFY(!Probe::fit(invalid, ids, train));
        invalid = features;
        invalid.dimensions = 3;
        MNE_VERIFY(!Probe::fit(invalid, ids, train));
        --train[1].begin;
        MNE_VERIFY(!Probe::fit(features, ids, train));
        ++train[1].begin;
        train.back().trial.sample = train.back().end;
        MNE_VERIFY(!Probe::fit(features, ids, train));
        const Point nonfinite{0, std::numeric_limits<double>::infinity()};
        train.back().trial = {train.back().begin, nonfinite};
        MNE_VERIFY(!Probe::fit(features, ids, train));
    }
};

MNE_TEST_MAIN(TestMLUBMProbe, MNE_TEST(syntheticDecoding), MNE_TEST(streamingScores), MNE_TEST(splitAndIdentity), MNE_TEST(invalidTraining))
