//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     speech_envelope_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Offline backward ridge decoder for aligned speech envelopes and EEG or MEG.
 */

#ifndef ML_DECODING_SPEECH_ENVELOPE_P_H
#define ML_DECODING_SPEECH_ENVELOPE_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/math/linalg_kernels.h>
#include <mne/math/matrix.h>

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
#include <utility>
#include <vector>

namespace mne::detail
{
/**
 * One contiguous block per call. Split stories before preprocessing and lagging; never concatenate
 * across a gap. Use the same channel order, units and fixed baseline corrections in every block.
 * No intercept or normalization is learned from the held-out recording.
 * @since 3.0.0
 */
class SpeechEnvelopeDecoder
{
public:
    /**
     * Predict envelope[t] from sensors[:, t + lag] for every inclusive integer lag. Positive lags
     * require future sensor samples (lastLagSamples / sampleRateHz seconds of lookahead if positive).
     * Discard warmupSamples from both streams before constructing complete windows.
     * @since 3.0.0
     */
    struct Settings
    {
        double sampleRateHz = 0.0;
        int firstLagSamples = 0;
        int lastLagSamples = 0;
        std::size_t warmupSamples = 0;
        double ridge = 0.0; /**< Positive penalty in squared sensor units, for a sum of squared errors. */
    };

    /** Audio timestamp in seconds from nominal block start at a sensor sample offset. @since 3.0.0 */
    struct ClockAnchor
    {
        std::size_t sample;
        double audioSeconds;
    };

    /** Signed initial offset and end-to-end drift, positive when audio time leads. @since 3.0.0 */
    struct ClockCheck
    {
        double offsetSamples;
        double maxErrorSamples;
        double driftPpm;

        /** Each anchor must map unambiguously to its stated sample. @since 3.0.0 */
        [[nodiscard]] bool aligned() const
        {
            return maxErrorSamples < 0.5;
        }
    };

    /**
     * Compare independent audio timestamps with the sensor clock, including the first and last
     * samples. End-to-end drift excludes constant offset. Check all anchors for local excursions.
     * This diagnostic cannot detect timing errors between anchors and never realigns the input.
     * @since 3.0.0
     */
    [[nodiscard]] static std::optional<ClockCheck> checkClock(std::span<const ClockAnchor> anchors, std::size_t samples, double sampleRateHz)
    {
        if (samples < 2 || !(sampleRateHz > 0.0 && std::isfinite(sampleRateHz)) || anchors.size() < 2 || anchors.front().sample != 0 || anchors.back().sample != samples - 1) {
            return std::nullopt;
        }
        ClockCheck result{anchors.front().audioSeconds * sampleRateHz, 0.0, 0.0};
        double error = 0.0;
        for (std::size_t i = 0; i < anchors.size(); ++i) {
            const auto& anchor = anchors[i];
            if (i && (anchor.sample <= anchors[i - 1].sample || anchor.audioSeconds <= anchors[i - 1].audioSeconds)) {
                return std::nullopt;
            }
            error = std::fma(anchor.audioSeconds, sampleRateHz, -static_cast<double>(anchor.sample));
            if (!std::isfinite(error)) {
                return std::nullopt;
            }
            result.maxErrorSamples = std::max(result.maxErrorSamples, std::abs(error));
        }
        result.driftPpm = (error - result.offsetSamples) / static_cast<double>(samples - 1) * 1e6;
        if (!std::isfinite(result.driftPpm)) {
            return std::nullopt;
        }
        return result;
    }

    /** Half-open interval on the sensor block clock. Candidate A is 0, B is 1. @since 3.0.0 */
    struct AttentionInterval
    {
        std::size_t begin;
        std::size_t end;
        std::size_t attended;
    };

    /** Counts by true speaker and paired mean Pearson correlations for one observation duration. @since 3.0.0 */
    struct AttentionScore
    {
        std::array<std::size_t, 2> windows{};
        std::array<std::size_t, 2> correct{};
        std::array<std::size_t, 2> abstained{};
        std::size_t paired = 0;
        double balancedAccuracy = 0.0;
        double attended = 0.0;
        double ignored = 0.0;
        double shuffled = 0.0;
    };

    /** Reconstruction in target units, indexed relative to the supplied sensor block. @since 3.0.0 */
    struct Prediction
    {
        std::size_t firstSample = 0;
        std::size_t blockSamples = 0;
        Vector<double> envelope;

        /** Pearson r on the valid support of a full aligned candidate, undefined for constant signals. @since 3.0.0 */
        [[nodiscard]] std::optional<double> correlation(std::span<const double> candidate) const
        {
            if (candidate.size() != blockSamples || firstSample > blockSamples || envelope.size() > blockSamples - firstSample || envelope.size() < 2) {
                return std::nullopt;
            }
            return pearson(envelope.view(), candidate.subspan(firstSample, envelope.size()));
        }

        /**
         * Pearson correlation on one complete observation within this block. Trim warmup and lag
         * context inside the observation so no sensor sample comes from an adjacent utterance.
         * @since 3.0.0
         */
        [[nodiscard]] std::optional<double> windowCorrelation(std::size_t begin, std::span<const double> candidate) const
        {
            if (begin > blockSamples || candidate.size() > blockSamples - begin || firstSample > blockSamples || envelope.size() > blockSamples - firstSample) {
                return std::nullopt;
            }
            const auto trim = blockSamples - envelope.size();
            if (candidate.size() <= trim || candidate.size() - trim < 3) {
                return std::nullopt;
            }
            const auto count = candidate.size() - trim;
            return pearson(envelope.view().subspan(begin, count), candidate.subspan(firstSample, count));
        }

        /**
         * Score frozen predictions on ordered, disjoint labelled intervals. Each observation contains
         * windowSamples sensor samples, including warmup and all lag context. Drop incomplete tails.
         * The control pairs each prediction with the next window's attended audio, wrapping at the end.
         * Correlation means share one denominator and exclude undefined triplets. Ties and undefined
         * decisions count against recall. Both speakers need at least one full observation.
         * @since 3.0.0
         */
        [[nodiscard]] std::optional<AttentionScore> attention(std::span<const double> a, std::span<const double> b,
                                                              std::span<const AttentionInterval> intervals, std::size_t windowSamples) const
        {
            if (a.size() != blockSamples || b.size() != blockSamples || firstSample > blockSamples || envelope.size() > blockSamples - firstSample) {
                return std::nullopt;
            }
            const auto trim = blockSamples - envelope.size();
            if (windowSamples <= trim || windowSamples - trim < 3) {
                return std::nullopt;
            }
            const auto count = windowSamples - trim;
            struct Window
            {
                std::size_t begin;
                std::size_t attended;
            };
            std::vector<Window> windows;
            AttentionScore score;
            std::size_t previousEnd = 0;
            for (const auto& interval : intervals) {
                if (interval.begin < previousEnd || interval.end > blockSamples || interval.begin >= interval.end || interval.attended > 1) {
                    return std::nullopt;
                }
                previousEnd = interval.end;
                for (auto begin = interval.begin; interval.end - begin >= windowSamples; begin += windowSamples) {
                    windows.push_back({begin, interval.attended});
                    ++score.windows[interval.attended];
                }
            }
            if (!score.windows[0] || !score.windows[1]) {
                return std::nullopt;
            }
            const std::array candidates{a, b};
            for (std::size_t i = 0; i < windows.size(); ++i) {
                const auto [begin, label] = windows[i];
                const auto next = windows[(i + 1) % windows.size()];
                const auto prediction = envelope.view().subspan(begin, count);
                const auto target = pearson(prediction, candidates[label].subspan(firstSample + begin, count));
                const auto other = pearson(prediction, candidates[1 - label].subspan(firstSample + begin, count));
                const auto control = pearson(prediction, candidates[next.attended].subspan(firstSample + next.begin, count));
                if (!target || !other || std::abs(*target - *other) < 1e-12) {
                    ++score.abstained[label];
                } else if (*target > *other) {
                    ++score.correct[label];
                }
                if (target && other && control) {
                    ++score.paired;
                    score.attended += *target;
                    score.ignored += *other;
                    score.shuffled += *control;
                }
            }
            if (score.paired) {
                const auto paired = static_cast<double>(score.paired);
                score.attended /= paired;
                score.ignored /= paired;
                score.shuffled /= paired;
            }
            for (std::size_t label = 0; label < 2; ++label) {
                score.balancedAccuracy += 0.5 * static_cast<double>(score.correct[label]) / static_cast<double>(score.windows[label]);
            }
            return score;
        }

    private:
        static std::optional<double> pearson(std::span<const double> x, std::span<const double> y)
        {
            // Pearson r is invariant to independent positive gains. Scale by powers of two before
            // subtracting the anchors so even opposite large samples and tiny squared deviations fit.
            const auto scale = [](std::span<const double> samples) {
                double peak = 0.0;
                for (double sample : samples) {
                    if (!std::isfinite(sample)) {
                        return 0.0;
                    }
                    peak = std::max(peak, std::abs(sample));
                }
                if (peak == 0.0) {
                    return 0.0;
                }
                const int exponent = std::clamp(-std::ilogb(peak), std::numeric_limits<double>::min_exponent - 1, std::numeric_limits<double>::max_exponent - 1);
                return std::scalbn(1.0, exponent);
            };
            const double sx = scale(x);
            const double sy = scale(y);
            if (sx == 0.0 || sy == 0.0) {
                return std::nullopt;
            }
            // Shift before averaging to preserve small fluctuations on a large fixed baseline.
            const double x0 = sx * x[0], y0 = sy * y[0];
            double mx = 0.0, my = 0.0;
            for (std::size_t i = 0; i < y.size(); ++i) {
                mx += sx * x[i] - x0;
                my += sy * y[i] - y0;
            }
            mx /= static_cast<double>(y.size());
            my /= static_cast<double>(y.size());
            double xx = 0.0, yy = 0.0, xy = 0.0;
            for (std::size_t i = 0; i < y.size(); ++i) {
                const double dx = (sx * x[i] - x0) - mx;
                const double dy = (sy * y[i] - y0) - my;
                xx += dx * dx;
                yy += dy * dy;
                xy += dx * dy;
            }
            if (!(xx > 0.0 && yy > 0.0 && std::isfinite(xx) && std::isfinite(yy) && std::isfinite(xy))) {
                return std::nullopt;
            }
            return std::clamp(xy / std::sqrt(xx) / std::sqrt(yy), -1.0, 1.0);
        }
    };

    /**
     * Fit baseline-relative envelope samples against channels by samples. Minimize
     * ||X w - y||² + ridge ||w||², without an intercept. Failed fits preserve the previous decoder.
     * @since 3.0.0
     */
    [[nodiscard]] bool fit(MatrixView<const double> sensors, std::span<const double> envelope, Settings settings)
    {
        if (envelope.size() != sensors.extent(1) || !(settings.sampleRateHz > 0.0 && std::isfinite(settings.sampleRateHz)) || !(settings.ridge > 0.0 && std::isfinite(settings.ridge))) {
            return false;
        }
        const auto design = delayed(sensors, settings);
        if (!design || design->x.extent(0) < 2) {
            return false;
        }
        const auto& x = design->x;
        const auto target = envelope.subspan(design->firstSample, x.extent(0));
        if (!finite(target)) {
            return false;
        }
        const auto components = std::min(x.extent(0), x.extent(1));
        Matrix<double> u(x.extent(0), components), vt(components, x.extent(1));
        Vector<double> singular(components), projected(components);
        if (!linalg::svd(x.view(), u.view(), singular.view(), vt.view())) {
            return false;
        }
        // Apply s / (s² + ridge) in the thin singular basis, without squaring the condition number.
        const double penalty = std::sqrt(settings.ridge);
        for (std::size_t i = 0; i < components; ++i) {
            const VectorView<const double> direction(&u[0, i], target.size());
            const double scale = std::hypot(singular[i], penalty);
            projected[i] = (singular[i] / scale) * (linalg::dot(direction, target) / scale);
        }
        auto weights = vt.T() * projected;
        if (!finite(weights.view())) {
            return false;
        }
        m_weights = std::move(weights);
        m_channels = sensors.extent(0);
        m_settings = settings;
        return true;
    }

    /** Decode a separate, possibly shorter or longer block at the calibration rate, without candidate audio. @since 3.0.0 */
    [[nodiscard]] std::optional<Prediction> predict(MatrixView<const double> sensors, double sampleRateHz) const
    {
        if (m_weights.size() == 0 || sensors.extent(0) != m_channels || sampleRateHz != m_settings.sampleRateHz) {
            return std::nullopt;
        }
        const auto design = delayed(sensors, m_settings);
        if (!design) {
            return std::nullopt;
        }
        auto envelope = design->x * m_weights;
        if (!finite(envelope.view())) {
            return std::nullopt;
        }
        return Prediction{design->firstSample, sensors.extent(1), std::move(envelope)};
    }

private:
    struct Design
    {
        std::size_t firstSample;
        Matrix<double> x;
    };

    static bool finite(std::span<const double> samples)
    {
        return std::ranges::all_of(samples, [](double value) { return std::isfinite(value); });
    }

    static std::optional<Design> delayed(MatrixView<const double> sensors, Settings settings)
    {
        const auto samples = sensors.extent(1);
        const std::int64_t first = settings.firstLagSamples;
        const std::int64_t last = settings.lastLagSamples;
        const auto past = static_cast<std::size_t>(std::max<std::int64_t>(0, -first));
        const auto future = static_cast<std::size_t>(std::max<std::int64_t>(0, last));
        if (!sensors.extent(0) || first > last || settings.warmupSamples >= samples || past >= samples - settings.warmupSamples || future >= samples - settings.warmupSamples - past) {
            return std::nullopt;
        }
        const auto start = settings.warmupSamples + past;
        const auto sensorStart = settings.warmupSamples + static_cast<std::size_t>(std::max<std::int64_t>(0, first));
        const auto lags = static_cast<std::size_t>(last - first + 1);
        Matrix<double> x(samples - start - future, sensors.extent(0) * lags);
        for (std::size_t channel = 0; channel < sensors.extent(0); ++channel) {
            for (std::size_t lag = 0; lag < lags; ++lag) {
                for (std::size_t i = 0; i < x.extent(0); ++i) {
                    x[i, channel * lags + lag] = sensors[channel, sensorStart + i + lag];
                }
            }
        }
        return Design{start, std::move(x)};
    }

    Settings m_settings;
    std::size_t m_channels = 0;
    Vector<double> m_weights;
};
} // namespace mne::detail

#endif // ML_DECODING_SPEECH_ENVELOPE_P_H
