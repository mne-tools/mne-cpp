//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     adaptive_lda_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Private shrinkage LDA for labelled BCI feature vectors.
 */

#ifndef ML_DECODING_ADAPTIVE_LDA_P_H
#define ML_DECODING_ADAPTIVE_LDA_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/realtime.h>
#include <mne/math/matrix.h>
#include <mne/math/linalg_kernels.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <utility>
#include <vector>

namespace mne::detail
{
/**
 * Equal-prior LDA: pool within-class scatter by effective sample mass, then shrink the ML covariance
 * towards its mean variance times the identity. Only predict() is intended for the scoring thread;
 * publish a frozen copy rather than fitting concurrently with prediction.
 * @since 3.0.0
 */
class AdaptiveLDA
{
public:
    /** Chronological trial identity, borrowed features and upstream quality flag. @since 3.0.0 */
    struct Trial
    {
        std::int64_t sample = -1;
        std::span<const double> features;
        bool valid = true;
    };

    /**
     * Fit a fresh calibration offline. Require every class in [0, classCount), strictly increasing sample
     * indices and nonzero within-class variance. Calibration observations have unit weight. Forgetting
     * applies only to subsequent supervised updates. A failed fit leaves the previous model intact.
     * @since 3.0.0
     */
    [[nodiscard]] bool fit(std::span<const Trial> trials, std::span<const int> labels, int classCount, double shrinkage = 0.1, double forgetting = 1.0)
    {
        if (classCount < 2 || trials.size() <= static_cast<std::size_t>(classCount) || trials.size() != labels.size()) {
            return false;
        }
        if (!(shrinkage > 0.0 && shrinkage <= 1.0) || !(forgetting > 0.0 && forgetting <= 1.0)) {
            return false;
        }
        const auto dimensions = trials.front().features.size();
        State candidate;
        candidate.classes.resize(static_cast<std::size_t>(classCount), ClassStats(dimensions));
        std::int64_t previous = -1;
        for (std::size_t i = 0; i < trials.size(); ++i) {
            if (trials[i].sample <= previous || !usable(trials[i], dimensions) || labels[i] < 0 || labels[i] >= classCount) {
                return false;
            }
            candidate.classes[static_cast<std::size_t>(labels[i])].add(trials[i].features);
            previous = trials[i].sample;
        }
        if (!candidate.solve(shrinkage)) {
            return false;
        }
        m_calibration = std::move(candidate);
        m_calibrationSample = previous;
        m_shrinkage = shrinkage;
        m_forgetting = forgetting;
        reset();
        return true;
    }

    /** Frozen scoring parameters only, without calibration scatter or pending trials. @since 3.0.0 */
    struct Discriminant
    {
        Vector<double> origin;  /**< Mean of the reference class. */
        Matrix<double> weights; /**< One column per non-reference class. */
        Vector<double> bias;    /**< Intercepts relative to the reference (bias[0] = 0). */

        /** Write log odds relative to class zero. Return the winning index (first on ties) or -1. @since 3.0.0 */
        [[nodiscard]] int predict(Trial trial, std::span<double> scores) const noexcept MNE_NONBLOCKING
        {
            if (scores.size() < 2 || scores.size() != bias.size() || weights.extent(0) != origin.size() || weights.extent(1) != scores.size() - 1 || !usable(trial, origin.size())) {
                return -1;
            }
            std::size_t best = 0;
            scores[0] = 0.0;
            for (std::size_t k = 1; k < scores.size(); ++k) {
                double score = bias[k];
                for (std::size_t i = 0; i < trial.features.size(); ++i) {
                    // Keep rounding identical whether the caller inlines frozen or adaptive prediction.
                    score = std::fma(trial.features[i] - origin[i], weights[i, k - 1], score);
                }
                if (!std::isfinite(score)) {
                    return -1;
                }
                scores[k] = score;
                if (score > scores[best]) {
                    best = k;
                }
            }
            return static_cast<int>(best);
        }
    };

    /** Copy the discriminant to score independently of subsequent updates. @since 3.0.0 */
    [[nodiscard]] Discriminant discriminant() const
    {
        return m_state.discriminant;
    }

    /**
     * Write log odds relative to class zero into one non-overlapping score per class. Return the winning
     * class (lowest index on ties), or -1 on failure, in which case the scores must be ignored.
     * @since 3.0.0
     */
    [[nodiscard]] int predict(Trial trial, std::span<double> scores) const noexcept MNE_NONBLOCKING
    {
        return m_state.discriminant.predict(trial, scores);
    }

    /**
     * Opt in offline: score before seeing a label, then retain a copy of the features, never the prediction.
     * Submit each trial once in sample order. Call discard() if confirmation will not arrive.
     * @since 3.0.0
     */
    [[nodiscard]] int predictForUpdate(Trial trial, std::span<double> scores)
    {
        if (trial.sample <= m_lastSample) {
            return -1;
        }
        const int prediction = predict(trial, scores);
        if (prediction >= 0) {
            m_pending.try_emplace(trial.sample, trial.features.begin(), trial.features.end());
            m_lastSample = trial.sample;
        }
        return prediction;
    }

    /**
     * Consume an independently confirmed label once, offline. Labels may be delayed: in confirmation order,
     * multiply only that class's prior observation weights by forgetting, then add the trial at unit weight.
     * A failed update changes neither the model nor pending trials. Copy the learner to checkpoint it.
     * @since 3.0.0
     */
    [[nodiscard]] bool learn(std::int64_t sample, int confirmedLabel)
    {
        const auto pending = m_pending.find(sample);
        if (pending == m_pending.end() || confirmedLabel < 0 || static_cast<std::size_t>(confirmedLabel) >= m_state.classes.size()) {
            return false;
        }
        State candidate;
        candidate.classes = m_state.classes;
        candidate.classes[static_cast<std::size_t>(confirmedLabel)].add(pending->second, m_forgetting);
        if (!candidate.solve(m_shrinkage)) {
            return false;
        }
        m_state = std::move(candidate);
        m_pending.erase(pending);
        return true;
    }

    /** Drop a missing label without advancing any class's forgetting clock. @since 3.0.0 */
    [[nodiscard]] bool discard(std::int64_t sample)
    {
        return m_pending.erase(sample) != 0;
    }

    /** Restore the calibration snapshot and clear outstanding confirmations for deterministic replay. @since 3.0.0 */
    void reset()
    {
        m_state = m_calibration;
        m_lastSample = m_calibrationSample;
        m_pending.clear();
    }

private:
    static bool usable(Trial trial, std::size_t dimensions) noexcept MNE_NONBLOCKING
    {
        if (!trial.valid || trial.sample < 0 || dimensions == 0 || trial.features.size() != dimensions) {
            return false;
        }
        for (double value : trial.features) {
            if (!std::isfinite(value)) {
                return false;
            }
        }
        return true;
    }

    struct ClassStats
    {
        explicit ClassStats(std::size_t dimensions)
        : mean(dimensions)
        , scatter(dimensions, dimensions)
        {
        }

        void add(std::span<const double> features, double forgetting = 1.0)
        {
            // Weighted Welford update. Visiting the lower triangle by column keeps both deltas at the old mean.
            const double previous = forgetting * mass;
            mass = previous + 1.0;
            for (std::size_t j = 0; j < mean.size(); ++j) {
                const double delta = features[j] - mean[j];
                for (std::size_t i = j; i < mean.size(); ++i) {
                    scatter[i, j] = forgetting * scatter[i, j] + (previous / mass) * delta * (features[i] - mean[i]);
                }
                mean[j] += delta / mass;
            }
        }

        double mass = 0.0;
        Vector<double> mean;
        Matrix<double> scatter;
    };

    struct State
    {
        std::vector<ClassStats> classes;
        Discriminant discriminant;

        bool solve(double shrinkage)
        {
            const auto n = classes.front().mean.size();
            Matrix<double> covariance(n, n);
            double total = 0.0;
            for (const auto& stats : classes) {
                if (stats.mass == 0.0) {
                    return false;
                }
                total += stats.mass;
                for (std::size_t j = 0; j < n; ++j) {
                    for (std::size_t i = j; i < n; ++i) {
                        covariance[i, j] += stats.scatter[i, j];
                    }
                }
            }
            double target = 0.0;
            for (std::size_t j = 0; j < n; ++j) {
                target += covariance[j, j] / total / static_cast<double>(n);
                for (std::size_t i = j; i < n; ++i) {
                    const double value = (1.0 - shrinkage) * covariance[i, j] / total;
                    covariance[i, j] = covariance[j, i] = value;
                }
            }
            if (!(target > 0.0 && std::isfinite(target))) {
                return false;
            }
            for (std::size_t i = 0; i < n; ++i) {
                covariance[i, i] += shrinkage * target;
            }

            // Centre at the first class to avoid subtracting large discriminants with a common offset.
            const auto columns = classes.size() - 1;
            Matrix<double> differences(n, columns), lower(n, n), intermediate(n, columns);
            for (std::size_t k = 0; k < columns; ++k) {
                for (std::size_t i = 0; i < n; ++i) {
                    differences[i, k] = classes[k + 1].mean[i] - classes.front().mean[i];
                }
            }
            using namespace linalg;
            if (!cholesky(covariance.view(), lower.view()) || !triangular_matrix_matrix_left_solve(lower.view(), lower_triangle, explicit_diagonal, differences.view(), intermediate.view())) {
                return false;
            }
            const auto upper = lower.transpose();
            auto& [origin, weights, bias] = discriminant;
            origin = classes.front().mean;
            weights = Matrix<double>(n, columns);
            if (!triangular_matrix_matrix_left_solve(upper.view(), upper_triangle, explicit_diagonal, intermediate.view(), weights.view())) {
                return false;
            }
            bias = Vector<double>(classes.size());
            for (std::size_t k = 0; k < columns; ++k) {
                for (std::size_t i = 0; i < n; ++i) {
                    bias[k + 1] -= 0.5 * differences[i, k] * weights[i, k];
                }
                if (!std::isfinite(bias[k + 1])) {
                    return false;
                }
            }
            return true;
        }
    };

    State m_state;
    State m_calibration;
    std::map<std::int64_t, std::vector<double>> m_pending;
    std::int64_t m_calibrationSample = -1;
    std::int64_t m_lastSample = -1;
    double m_shrinkage = 0.1;
    double m_forgetting = 1.0;
};
} // namespace mne::detail

#endif // ML_DECODING_ADAPTIVE_LDA_P_H
