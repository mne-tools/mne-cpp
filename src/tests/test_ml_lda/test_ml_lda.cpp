//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_ml_lda.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Independent oracles for shrinkage LDA and offline speech envelope decoding.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/allocation_counter.h"
#include "../common/mne_test.h"
#include <mne/ml/decoding/adaptive_lda_p.h>
#include <mne/ml/decoding/eeg_image_retrieval_p.h>
#include <mne/ml/decoding/speech_envelope_p.h>
#include <mne/ml/decoding/speech_retrieval_p.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace
{
using mne::detail::AdaptiveLDA;
using mne::detail::SpeechEnvelopeDecoder;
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
    void eegImageRetrieval()
    {
        // Four cardinal training directions have zero mean, population SD 1/sqrt(2) and
        // standardized Gram matrix 4I. Unit ridge gives a total gain 4/5. The third EEG
        // coordinate is constant in training and must stay ignored on every test trial.
        mne::detail::ImageIdentity images[]{{0, 0}, {1, 1}, {2, 2}, {3, 3}, {4, 4}, {5, 5}, {6, 6}};
        double features[]{1, 0, -1, 0, 0, 1, 0, -1, 2, 0, 0, 3, -1, 0};
        mne::detail::ImageTrial trials[]{{10, 0, false}, {13, 1, false}, {16, 2, false}, {19, 3, false}, {22, 4, true}, {25, 4, true}, {28, 5, true}};
        double eeg[]{1, 0, 0.1, -1, 0, 0.1, 0, 1, 0.1, 0, -1, 0.1, 3, 4, 1e6, -1, 0, -2e6, 0, 2, 3e6};
        const auto evaluate = [&](bool strict = true, double ridge = 1.0) {
            return mne::detail::retrieve_eeg_images(images, mne::MatrixView<const double>(features, 2, 7), trials, mne::MatrixView<const double>(eeg, 3, 7), 3, strict, ridge, 2);
        };
        const auto result = evaluate();
        MNE_VERIFY(result);
        MNE_COMPARE(result->sharedConcepts, 0u);
        MNE_VERIFY(std::abs(result->targetCosines[0] - 0.6) < 1e-12);
        MNE_VERIFY(std::abs(result->targetCosines[1] + 1.0) < 1e-12);
        MNE_COMPARE(result->single.ranks, (std::vector<std::size_t>{2, 3, 1}));
        MNE_COMPARE(result->single.topK, 2.0 / 3.0);
        MNE_COMPARE(result->averaged.ranks, (std::vector<std::size_t>{2, 1}));
        MNE_COMPARE(result->averaged.medianRank, 1.5);
        MNE_COMPARE(result->repetitions, (std::vector<std::size_t>{2, 1}));
        MNE_VERIFY(!evaluate(true, 0));
        images[6].conceptId = 0; // Even an unused distractor must respect the concept split.
        MNE_VERIFY(!evaluate());
        const auto shared = evaluate(false);
        MNE_VERIFY(shared);
        MNE_COMPARE(shared->sharedConcepts, 1u);
        images[6].conceptId = 6;
        trials[4].heldOut = false;
        MNE_VERIFY(!evaluate(false)); // Repetitions cannot cross the split.
        trials[4].heldOut = true;
        trials[4].begin = 21;
        MNE_VERIFY(!evaluate());
        trials[4].begin = 22;
        trials[4].image = 77;
        MNE_VERIFY(!evaluate());
        trials[4].image = 4;
        images[6].image = 4;
        MNE_VERIFY(!evaluate());
        images[6].image = 6;
        features[12] = 0;
        MNE_VERIFY(!evaluate());
        features[12] = -1;
        eeg[20] = std::numeric_limits<double>::quiet_NaN();
        MNE_VERIFY(!evaluate());
        std::ranges::fill(eeg, 0.1);
        MNE_VERIFY(!evaluate());
    }

    void envelopeHeldOutBlock()
    {
        // Interleaved channels. NumPy oracle: sliding_window_view over each channel after the
        // two-sample warmup; solve(X.T @ X + 2*I, X.T @ y[3:-1]), then Z @ w and corrcoef.
        const double train[]{87, 31, 91, 52, 2, 1, -1, 2, 3, -1, 0, 3, 4, 0, 1, 2, -2, 1, 1, -2, 2, 1};
        const double target[]{53, 97, 2, -1, 0, 1, -2, 4, 3, -1, 2};
        const double test[]{100, 70, -2, 1, 1, 3, 3, -2, 0, -1, -2, 3, 4, 2, 1, 1};
        const double expected[]{-0.24239198413859964, 3.380906441697384, -0.2340354752431788, -3.069187369429551};
        SpeechEnvelopeDecoder decoder;
        MNE_VERIFY(decoder.fit(mne::MatrixView<const double>(train, 2, 11), target, {64.0, -1, 1, 2, 2.0}));
        const auto result = decoder.predict(mne::MatrixView<const double>(test, 2, 8), 64.0);
        MNE_VERIFY(result);
        MNE_COMPARE(result->firstSample, 3u);
        MNE_COMPARE(result->envelope.size(), 4u);
        for (std::size_t i = 0; i < result->envelope.size(); ++i) {
            MNE_VERIFY(std::abs(result->envelope[i] - expected[i]) < 1e-11);
        }
        const double attended[]{91, 92, 93, -2, 1, 3, -1, 94};
        const double ignored[]{91, 92, 93, 2, 0, 1, 1, 94};
        const double shuffled[]{91, 92, 93, 1, -2, -1, 3, 94};
        const auto a = result->correlation(attended);
        const auto b = result->correlation(ignored);
        const auto control = result->correlation(shuffled);
        MNE_VERIFY(a && b && control);
        MNE_VERIFY(std::abs(*a - 0.35684406280673847) < 1e-11);
        MNE_VERIFY(std::abs(*b + 0.5596579108479022) < 1e-11);
        MNE_VERIFY(std::abs(*control + 0.9064251747529185) < 1e-11);
    }

    void envelopeLagSignAndRidge()
    {
        // EEG follows the target by two samples (31.25 ms). Two identical channels give the
        // closed-form total gain 2 * sum(y²) / (2 * sum(y²) + ridge) = 10/11.
        const double train[]{99, 89, 98, 88, 1, 1, -2, -2, 2, 2, -1, -1};
        const double target[]{1, -2, 2, -1, 500, 600};
        const double test[]{77, 88, 55, 66, 0, 0, 3, 3, -2, -2, 4, 4, 1, 1};
        const double truth[]{0, 3, -2, 4, 1, 999, 998};
        SpeechEnvelopeDecoder decoder;
        MNE_VERIFY(decoder.fit(mne::MatrixView<const double>(train, 2, 6), target, {64.0, 2, 2, 0, 2.0}));
        const auto result = decoder.predict(mne::MatrixView<const double>(test, 2, 7), 64.0);
        MNE_VERIFY(result);
        MNE_COMPARE(result->firstSample, 0u);
        MNE_COMPARE(result->envelope.size(), 5u);
        for (std::size_t i = 0; i < result->envelope.size(); ++i) {
            MNE_VERIFY(std::abs(result->envelope[i] - truth[i] * 10.0 / 11.0) < 1e-12);
        }
        const auto score = result->correlation(truth);
        MNE_VERIFY(score && std::abs(*score - 1.0) < 1e-12);

        // Negative lags drop the beginning, not the end. Never borrow context from another block.
        const double leading[]{1, -2, 2, -1, 31, 32};
        const double delayed[]{42, 41, 1, -2, 2, -1};
        MNE_VERIFY(decoder.fit(mne::MatrixView<const double>(leading, 1, 6), delayed, {64.0, -2, -2, 0, 2.0}));
        const auto shorter = decoder.predict(mne::MatrixView<const double>(leading, 1, 4), 64.0);
        MNE_VERIFY(shorter);
        MNE_COMPARE(shorter->firstSample, 2u);
        MNE_COMPARE(shorter->envelope.size(), 2u);
        MNE_VERIFY(std::abs(shorter->envelope[0] - 5.0 / 6.0) < 1e-12);
        MNE_VERIFY(std::abs(shorter->envelope[1] + 5.0 / 3.0) < 1e-12);
    }

    void envelopeCorrelationScaleAndSupport()
    {
        // On the aligned support, [1, 0, -1] and [1, -1, 0] are centred, with dot product 1
        // and squared norms 2. Neither gain nor the discarded samples should affect r = 1/2.
        const double nan = std::numeric_limits<double>::quiet_NaN();
        SpeechEnvelopeDecoder::Prediction prediction{1, 5, mne::Vector<double>(3)};
        for (double gain : {0x1p-600, 0x1p1023}) {
            prediction.envelope[0] = gain;
            prediction.envelope[1] = 0.0;
            prediction.envelope[2] = -gain;
            for (double audio : {0x1p-600, 0x1p1023}) {
                const double candidate[]{nan, audio, -audio, 0.0, nan};
                const auto score = prediction.correlation(candidate);
                MNE_VERIFY(score && std::abs(*score - 0.5) < 1e-14);
            }
        }
        // Three adjacent representable values at a large DC offset. The anchor preserves both steps.
        const double offset = 0x1p600;
        const double step = 0x1p548;
        const double inverted[]{nan, offset, offset + step, offset + 2.0 * step, nan};
        const auto score = prediction.correlation(inverted);
        MNE_VERIFY(score && std::abs(*score + 1.0) < 1e-14);
        prediction.envelope[1] = std::numeric_limits<double>::infinity();
        MNE_VERIFY(!prediction.correlation(inverted));
    }

    void speechRetrieval()
    {
        using mne::detail::retrieve_speech;
        using mne::detail::SpeechItem;
        using mne::detail::SpeechQuery;
        // Two orthogonal centred shapes and the negative of the first give exact ranks 1, 2 and 3.
        // The large unscored values must not enter the Pearson correlations.
        const double a[]{-200, 1, 0, -1, 0, 100};
        const double b[]{-200, 0, 1, 0, -1, 100};
        const double c[]{-200, -1, 0, 1, 0, 100};
        const double flat[]{0, 1, 1, 1, 1, 0};
        std::span<const double> candidates[]{a, b, c};
        SpeechEnvelopeDecoder::Prediction prediction{1, 18, mne::Vector<double>(16)};
        std::ranges::fill(prediction.envelope.view(), 100.0);
        for (const auto offset : {0u, 6u, 12u}) {
            std::ranges::copy(candidates[0].subspan(1, 4), prediction.envelope.view().begin() + offset);
        }
        const SpeechItem training{10, 4, 0};
        SpeechItem gallery[]{{20, 7, 0}, {21, 7, 1}, {22, 8, 1}};
        SpeechQuery queries[]{{0, 20}, {6, 21}, {12, 22}};
        const auto evaluate = [&] {
            return retrieve_speech(prediction, training, gallery, candidates, queries, 2);
        };
        const auto result = evaluate();
        MNE_VERIFY(result);
        MNE_COMPARE(result->trials[0].rank, 1u);
        MNE_COMPARE(result->trials[1].rank, 2u);
        MNE_COMPARE(result->trials[2].rank, 3u);
        MNE_COMPARE(result->speakers[0].top1, 1u);
        MNE_COMPARE(result->speakers[1].trials, 2u);
        MNE_COMPARE(result->speakers[1].top1, 0u);
        MNE_COMPARE(result->speakers[1].topK, 1u);
        candidates[2] = a;
        const auto tie = evaluate();
        MNE_VERIFY(tie);
        MNE_COMPARE(tie->trials[0].rank, 2u);
        MNE_COMPARE(tie->trials[2].rank, 2u);
        MNE_VERIFY(!tie->trials[0].winner && !tie->trials[2].winner);
        MNE_VERIFY(result->trials[2].winner && *result->trials[2].winner == 0u);
        candidates[2] = flat;
        MNE_VERIFY(!evaluate());
        candidates[2] = candidates[0].first(5);
        MNE_VERIFY(!evaluate());
        candidates[2] = c;
        gallery[0].sourceAudio = 4;
        MNE_VERIFY(!evaluate());
        gallery[0].sourceAudio = 7;
        gallery[0].utterance = 10;
        MNE_VERIFY(!evaluate());
        gallery[0].utterance = 21;
        MNE_VERIFY(!evaluate());
        gallery[0].utterance = 20;
        queries[2].utterance = 30;
        MNE_VERIFY(!evaluate());
        queries[2].utterance = 22;
        queries[2].begin = 11;
        MNE_VERIFY(!evaluate());
        queries[2].begin = 13;
        MNE_VERIFY(!evaluate());
        queries[2].begin = 12;
        MNE_VERIFY(!retrieve_speech(prediction, training, gallery, candidates, queries, 4));
    }

    void speechTranscriptErrors()
    {
        using mne::detail::score_speech_tokens;
        using mne::detail::SpeechTranscript;
        mne::detail::SpeechRetrieval scores;
        // Correct, then no winner. The last trial retrieves the first transcript across speakers.
        scores.trials = {{0, 0, 1, 1.0, false}, {1, std::nullopt, 2, 0.5, false}, {2, 0, 2, 0.0, true}};
        const SpeechTranscript gallery[]{{{1, 2}, {7}}, {{1, 3, 4}, {8, 9}}, {{1, 2, 4}, {7, 9}}};
        const auto retrieved = score_speech_tokens(scores, gallery, {}, 100);
        MNE_VERIFY(retrieved);
        MNE_COMPARE((*retrieved)[0].phonemeEdits, 3u);
        MNE_COMPARE((*retrieved)[0].phonemes, 5u);
        MNE_COMPARE((*retrieved)[0].wordEdits, 2u);
        MNE_COMPARE((*retrieved)[0].words, 3u);
        MNE_COMPARE((*retrieved)[1].phonemeEdits, 1u);
        MNE_COMPARE((*retrieved)[1].wordEdits, 1u);
        // A shifted sequence costs one insertion and one deletion across tokens. Excess output
        // can exceed the reference length. Never clip an error rate at one.
        const SpeechTranscript supplied[]{{{2, 1}, {7}}, {{4, 1, 3}, {8, 9}}, {{1, 2, 4}, {1, 2, 3, 4, 5}}};
        const auto external = score_speech_tokens(scores, gallery, supplied, 100);
        MNE_VERIFY(external);
        MNE_COMPARE((*external)[0].phonemeEdits, 4u);
        MNE_COMPARE((*external)[0].wordEdits, 0u);
        MNE_COMPARE((*external)[1].phonemeEdits, 0u);
        MNE_COMPARE((*external)[1].wordEdits, 5u);
        MNE_VERIFY(!score_speech_tokens(scores, gallery, supplied, 4));
        MNE_VERIFY(!score_speech_tokens(scores, gallery, std::span(supplied).first(2), 100));
        MNE_VERIFY(!score_speech_tokens(scores, std::span(gallery).first(2), {}, 100));
        const SpeechTranscript empty[3]{};
        MNE_VERIFY(!score_speech_tokens(scores, empty, {}, 100));
    }

    void envelopeClockAlignment()
    {
        // At 64 Hz, 1/512 s is 1/8 sample. The clock gains another 1/8 sample over 1024 ticks.
        using Anchor = SpeechEnvelopeDecoder::ClockAnchor;
        const Anchor fast[]{{0, 1.0 / 512}, {512, 8.0 + 1.5 / 512}, {1024, 16.0 + 2.0 / 512}};
        const auto check = SpeechEnvelopeDecoder::checkClock(fast, 1025, 64.0);
        MNE_VERIFY(check && check->aligned());
        MNE_COMPARE(check->offsetSamples, 0.125);
        MNE_COMPARE(check->maxErrorSamples, 0.25);
        MNE_COMPARE(check->driftPpm, 122.0703125);
        const Anchor slow[]{{0, 0.0}, {1024, 16.0 - 1.0 / 512}};
        const auto lagging = SpeechEnvelopeDecoder::checkClock(slow, 1025, 64.0);
        MNE_VERIFY(lagging && lagging->aligned());
        MNE_COMPARE(lagging->driftPpm, -122.0703125);
        // Matching endpoints cannot rule out a local mismatch of half a sample.
        const Anchor slipped[]{{0, 0.0}, {512, 8.0 - 1.0 / 128}, {1024, 16.0}};
        const auto jump = SpeechEnvelopeDecoder::checkClock(slipped, 1025, 64.0);
        MNE_VERIFY(jump && !jump->aligned());
        MNE_COMPARE(jump->driftPpm, 0.0);
        MNE_COMPARE(jump->maxErrorSamples, 0.5);
        const Anchor repeated[]{{0, 0.0}, {1024, 0.0}};
        const Anchor outOfOrder[]{{0, 0.0}, {512, 8.0}, {511, 9.0}, {1024, 16.0}};
        const Anchor invalid[]{{0, 0.0}, {1024, std::numeric_limits<double>::quiet_NaN()}};
        MNE_VERIFY(!SpeechEnvelopeDecoder::checkClock(repeated, 1025, 64.0));
        MNE_VERIFY(!SpeechEnvelopeDecoder::checkClock(outOfOrder, 1025, 64.0));
        MNE_VERIFY(!SpeechEnvelopeDecoder::checkClock(invalid, 1025, 64.0));
        MNE_VERIFY(!SpeechEnvelopeDecoder::checkClock(fast, 1024, 64.0));
        MNE_VERIFY(!SpeechEnvelopeDecoder::checkClock(fast, 1025, 0.0));
        MNE_VERIFY(!SpeechEnvelopeDecoder::checkClock({}, 1025, 64.0));
    }

    void attentionWindows()
    {
        // Each five-sample window loses one sample on either side. Values at those boundaries and
        // in the gap must not enter the scores. Signs below give exact +/-1 Pearson correlations.
        using Interval = SpeechEnvelopeDecoder::AttentionInterval;
        const Interval intervals[]{{0, 10, 0}, {11, 27, 1}};
        SpeechEnvelopeDecoder::Prediction prediction{1, 27, mne::Vector<double>(25)};
        const auto nan = std::numeric_limits<double>::quiet_NaN();
        std::ranges::fill(prediction.envelope.view(), nan);
        std::array<double, 27> a, b;
        a.fill(nan);
        b.fill(nan);
        const auto window = [&](std::size_t begin, double left, double right) {
            for (std::size_t j = 0; j < 3; ++j) {
                const auto x = 1.0 - static_cast<double>(j);
                prediction.envelope[begin + j] = x;
                a[begin + j + 1] = left * x;
                b[begin + j + 1] = right * x;
            }
        };
        window(0, 1, -1);
        window(5, -1, 1);
        window(11, 1, 1); // tie
        window(16, -1, 1);
        window(21, 0, 1); // constant distractor
        const auto score = prediction.attention(a, b, intervals, 5);
        MNE_VERIFY(score);
        MNE_COMPARE(score->windows[0], 2u);
        MNE_COMPARE(score->windows[1], 3u);
        MNE_COMPARE(score->correct[0], 1u);
        MNE_COMPARE(score->correct[1], 1u);
        MNE_COMPARE(score->abstained[0], 0u);
        MNE_COMPARE(score->abstained[1], 2u);
        MNE_VERIFY(std::abs(score->balancedAccuracy - 5.0 / 12.0) < 1e-14);
        MNE_COMPARE(score->paired, 4u);
        MNE_VERIFY(std::abs(score->attended - 0.5) < 1e-14);
        MNE_VERIFY(std::abs(score->ignored) < 1e-14);
        MNE_VERIFY(std::abs(score->shuffled - 0.5) < 1e-14);

        const Interval overlap[]{{0, 11, 0}, {10, 27, 1}};
        const Interval beyond[]{{0, 10, 0}, {11, 28, 1}};
        const Interval invalid[]{{0, 10, 0}, {11, 27, 2}};
        MNE_VERIFY(!prediction.attention(a, b, overlap, 5));
        MNE_VERIFY(!prediction.attention(a, b, beyond, 5));
        MNE_VERIFY(!prediction.attention(a, b, invalid, 5));
        MNE_VERIFY(!prediction.attention(a, b, intervals, 4));
        MNE_VERIFY(!prediction.attention(a, b, intervals, 11));
        MNE_VERIFY(!prediction.attention({}, b, intervals, 5));
        a.fill(1.0);
        const auto constant = prediction.attention(a, b, intervals, 5);
        MNE_VERIFY(constant);
        MNE_COMPARE(constant->paired, 0u);
        MNE_COMPARE(constant->abstained[0], 2u);
        MNE_COMPARE(constant->abstained[1], 3u);
        MNE_COMPARE(constant->balancedAccuracy, 0.0);
    }

    void envelopeInvalidInputs()
    {
        SpeechEnvelopeDecoder decoder;
        const double samples[]{1, 2, 3, 4};
        const mne::MatrixView<const double> sensors(samples, 1, 4);
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double bad[]{1, nan, 3, 4};
        const double constant[]{0.1, 0.1, 0.1, 0.1};
        const SpeechEnvelopeDecoder::Settings settings{64.0, 0, 1, 0, 1.0};
        MNE_VERIFY(!decoder.predict(sensors, 64.0));
        MNE_VERIFY(decoder.fit(sensors, samples, settings));
        for (double invalid : {-1.0, 0.0, nan, std::numeric_limits<double>::infinity()}) {
            MNE_VERIFY(!decoder.fit(sensors, samples, {invalid, 0, 1, 0, 1.0}));
            MNE_VERIFY(!decoder.fit(sensors, samples, {64.0, 0, 1, 0, invalid}));
        }
        MNE_VERIFY(!decoder.fit(sensors, samples, {64.0, 1, 0, 0, 1.0}));
        MNE_VERIFY(!decoder.fit(sensors, samples, {64.0, std::numeric_limits<int>::min(), 1, 0, 1.0}));
        MNE_VERIFY(!decoder.fit(sensors, samples, {64.0, 0, 1, 3, 1.0}));
        MNE_VERIFY(!decoder.fit(sensors, {}, settings));
        MNE_VERIFY(!decoder.fit(sensors, bad, settings));
        const mne::MatrixView<const double> nonfinite(bad, 1, 4);
        MNE_VERIFY(!decoder.fit(nonfinite, samples, settings));
        MNE_VERIFY(!decoder.predict(sensors, 128.0));
        MNE_VERIFY(!decoder.predict(mne::MatrixView<const double>(samples, 2, 2), 64.0));
        MNE_VERIFY(!decoder.predict(mne::MatrixView<const double>(samples, 1, 1), 64.0));
        MNE_VERIFY(!decoder.predict(nonfinite, 64.0));
        const auto result = decoder.predict(sensors, 64.0);
        MNE_VERIFY(result);
        MNE_VERIFY(!result->correlation({}));
        MNE_VERIFY(!result->correlation(constant));
        MNE_VERIFY(!result->correlation(bad));
        const auto single = decoder.predict(mne::MatrixView<const double>(samples, 1, 2), 64.0);
        MNE_VERIFY(single && single->envelope.size() == 1);
        MNE_VERIFY(!single->correlation({samples, 2}));
    }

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

MNE_TEST_MAIN(TestMLLDA, MNE_TEST(imbalancedBatch), MNE_TEST(frozenScoring), MNE_TEST(weightedDrift), MNE_TEST(delayedLabelsAndReplay), MNE_TEST(binaryRecalibration), MNE_TEST(failedUpdatesAreAtomic), MNE_TEST(invalidCalibrationAndPrediction), MNE_TEST(envelopeHeldOutBlock), MNE_TEST(envelopeLagSignAndRidge), MNE_TEST(envelopeCorrelationScaleAndSupport), MNE_TEST(envelopeInvalidInputs), MNE_TEST(attentionWindows), MNE_TEST(envelopeClockAlignment), MNE_TEST(speechRetrieval), MNE_TEST(speechTranscriptErrors), MNE_TEST(eegImageRetrieval))
