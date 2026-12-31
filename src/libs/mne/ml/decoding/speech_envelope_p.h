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
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <utility>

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
            const auto y = candidate.subspan(firstSample, envelope.size());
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
            const double sx = scale(envelope.view());
            const double sy = scale(y);
            if (sx == 0.0 || sy == 0.0) {
                return std::nullopt;
            }
            // Shift before averaging to preserve small fluctuations on a large fixed baseline.
            const double x0 = sx * envelope[0], y0 = sy * y[0];
            double mx = 0.0, my = 0.0;
            for (std::size_t i = 0; i < y.size(); ++i) {
                mx += sx * envelope[i] - x0;
                my += sy * y[i] - y0;
            }
            mx /= static_cast<double>(y.size());
            my /= static_cast<double>(y.size());
            double xx = 0.0, yy = 0.0, xy = 0.0;
            for (std::size_t i = 0; i < y.size(); ++i) {
                const double dx = (sx * envelope[i] - x0) - mx;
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
