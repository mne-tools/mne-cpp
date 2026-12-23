//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     universal_brain_probe_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Private linear probe for pooled Universal Brain Model embeddings.
 */

#ifndef ML_DECODING_UNIVERSAL_BRAIN_PROBE_P_H
#define ML_DECODING_UNIVERSAL_BRAIN_PROBE_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "adaptive_lda_p.h"
#include <mne/base/error.h>
#include <mne/ml/ml_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mne::detail
{
/**
 * Frozen equal-prior shrinkage LDA on one pooled embedding per event. Fit and evaluate offline on a single
 * recording's sample clock. Only predict() is for streaming; it does not impose an evaluation split on replay.
 * @since 3.0.0
 */
class MLSHARED_EXPORT UniversalBrainProbe
{
public:
    /** Identity of the encoder and of the embedding extraction recipe. @since 3.0.0 */
    struct Features
    {
        std::string modelId;        /**< ManifestModel::id. */
        std::string modality;       /**< UniversalBrainEncoder metadata mne_cpp.device: eeg or meg. */
        std::string weights;        /**< mne_cpp.weights, including seed for random initialisation. */
        std::string weightsLicence; /**< mne_cpp.weights_licence, retained with the result. */
        std::string weightsSha256;  /**< mne_cpp.weights_sha256 for released weights. */
        std::string attribution;    /**< mne_cpp.attribution for released weights. */
        std::string featureId;      /**< Versioned preprocessing, window alignment and token pooling recipe. */
        std::size_t dimensions = 0; /**< Pooled width, at most the base encoder's 768. */

        bool operator==(const Features&) const = default;
    };

    /**
     * An event and its full input support [begin, end), not just the selected token times. The trial sample is
     * the event anchor. Include encoder context and any filter support; fit upstream statistics on training only.
     * @since 3.0.0
     */
    struct Event
    {
        std::int64_t begin = -1;
        std::int64_t end = -1;
        int conditionId = -1;
        AdaptiveLDA::Trial trial{};
    };

    /** One held-out prediction, aligned to the event, with scores in conditionIds() order. @since 3.0.0 */
    struct Decision
    {
        std::int64_t sample = -1;
        int actual = -1;
        int predicted = -1;
        std::vector<double> scores;
    };

    /** Held-out accuracy (fraction correct) and decisions in chronological order. @since 3.0.0 */
    struct Evaluation
    {
        double accuracy = 0.0;
        std::vector<Decision> decisions;
    };

    /**
     * Fit only on chronological, disjoint training windows. All 2–16 distinct nonnegative condition IDs must
     * occur. Their supplied order defines the reference class, score order and tie break. Require nonzero
     * pooled within-class variance and shrinkage in (0, 1].
     * @since 3.0.0
     */
    [[nodiscard]] static Expected<UniversalBrainProbe> fit(const Features& features, std::span<const int> conditionIds,
                                                           std::span<const Event> training, double shrinkage = 0.1);

    /** Evaluate disjoint windows starting at or after the exclusive training end, without updates. @since 3.0.0 */
    [[nodiscard]] Expected<Evaluation> evaluate(const Features& features, std::span<const Event> heldOut) const;

    /**
     * Write log odds relative to the first condition into a separate caller buffer. Return the winning condition
     * ID or nullopt for an incompatible embedding, invalid trial or unusable scores; then ignore the buffer.
     * @since 3.0.0
     */
    [[nodiscard]] std::optional<int> predict(const Features& features, AdaptiveLDA::Trial trial, std::span<double> scores) const noexcept MNE_NONBLOCKING;

    /**
     * @return Deterministic compact UTF-8 JSON (mne-cpp.ubm-linear-probe/1). Only the frozen discriminant,
     *          training boundary, shrinkage, condition IDs and feature identity travel with the probe.
     * @since 3.0.0
     */
    [[nodiscard]] std::string toJson() const;

    /**
     * Load a frozen probe only for the expected encoder and feature recipe. No fitting or encoder access.
     * @return The probe or ErrorCode::Format for malformed or incompatible input.
     * @since 3.0.0
     */
    [[nodiscard]] static Expected<UniversalBrainProbe> fromJson(std::string_view json, const Features& expected);

    /** @return The embedding identity and licence. @since 3.0.0 */
    [[nodiscard]] const Features& features() const noexcept
    {
        return m_features;
    }

    /** @return The mapping from score indices to original condition IDs. @since 3.0.0 */
    [[nodiscard]] std::span<const int> conditionIds() const noexcept
    {
        return m_conditionIds;
    }

private:
    UniversalBrainProbe() = default;

    Features m_features;
    std::vector<int> m_conditionIds;
    std::int64_t m_trainingEnd = 0;
    double m_shrinkage = 0.0;
    AdaptiveLDA::Discriminant m_discriminant;
};
} // namespace mne::detail

#endif // ML_DECODING_UNIVERSAL_BRAIN_PROBE_P_H
