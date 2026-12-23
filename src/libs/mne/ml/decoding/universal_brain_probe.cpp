//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     universal_brain_probe.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Offline calibration, held-out evaluation and frozen scoring of Universal Brain Model embeddings.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "universal_brain_probe_p.h"
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <utility>

namespace mne::detail
{
namespace
{
bool valid_text(std::string_view text)
{
    return text.find_first_not_of(" \t\r\n") != std::string_view::npos && !text.contains('\0') && is_utf8(text);
}

bool valid_features(const UniversalBrainProbe::Features& features)
{
    if (features.dimensions == 0 || features.dimensions > 768 || (features.modality != "eeg" && features.modality != "meg") ||
        !valid_text(features.modelId) || !valid_text(features.featureId) || !valid_text(features.weights) || !valid_text(features.weightsLicence)) {
        return false;
    }
    if (features.modelId.starts_with("universal-brain-") && !features.modelId.ends_with("-" + features.modality)) {
        return false;
    }
    const auto& hash = features.weightsSha256;
    if (!hash.empty() && (hash.size() != 64 || hash.find_first_not_of("0123456789abcdef") != std::string::npos)) {
        return false;
    }
    if (features.weights.starts_with("release ") || features.weightsLicence == "CC-BY-NC-4.0") {
        return features.weightsLicence == "CC-BY-NC-4.0" && !hash.empty() && valid_text(features.attribution);
    }
    return features.attribution.empty() || valid_text(features.attribution);
}

bool valid_conditions(std::span<const int> ids)
{
    // Bound the per-class dense calibration scatter before fitting.
    return ids.size() >= 2 && ids.size() <= 16 && std::ranges::all_of(ids, [ids](int id) { return id >= 0 && std::ranges::count(ids, id) == 1; });
}

bool valid_window(const UniversalBrainProbe::Event& event, std::int64_t previousEnd, std::size_t dimensions)
{
    return previousEnd <= event.begin && event.begin <= event.trial.sample && event.trial.sample < event.end && event.trial.features.size() == dimensions;
}
} // namespace

Expected<UniversalBrainProbe> UniversalBrainProbe::fit(const Features& features, std::span<const int> conditionIds,
                                                       std::span<const Event> training, double shrinkage)
{
    if (!valid_features(features) || !valid_conditions(conditionIds)) {
        return fail(ErrorCode::InvalidArgument, "Invalid UBM feature identity or condition IDs");
    }
    std::vector<AdaptiveLDA::Trial> trials;
    std::vector<int> labels;
    std::int64_t end = 0;
    for (const auto& event : training) {
        const auto id = std::ranges::find(conditionIds, event.conditionId);
        if (id == conditionIds.end() || !valid_window(event, end, features.dimensions)) {
            return fail(ErrorCode::InvalidArgument, "Invalid or overlapping UBM training event at sample {}", event.trial.sample);
        }
        trials.push_back(event.trial);
        labels.push_back(static_cast<int>(id - conditionIds.begin()));
        end = event.end;
    }
    AdaptiveLDA lda;
    if (!lda.fit(trials, labels, static_cast<int>(conditionIds.size()), shrinkage)) {
        return fail(ErrorCode::InvalidArgument, "Cannot fit UBM probe: check training embeddings, class coverage, variance and shrinkage");
    }
    UniversalBrainProbe probe;
    probe.m_features = features;
    probe.m_conditionIds.assign(conditionIds.begin(), conditionIds.end());
    probe.m_trainingEnd = end;
    probe.m_discriminant = lda.discriminant();
    return probe;
}

std::optional<int> UniversalBrainProbe::predict(const Features& features, AdaptiveLDA::Trial trial, std::span<double> scores) const noexcept MNE_NONBLOCKING
{
    if (features != m_features || scores.size() != m_conditionIds.size()) {
        return std::nullopt;
    }
    const int index = m_discriminant.predict(trial, scores);
    if (index < 0) {
        return std::nullopt;
    }
    return m_conditionIds[static_cast<std::size_t>(index)];
}

Expected<UniversalBrainProbe::Evaluation> UniversalBrainProbe::evaluate(const Features& features, std::span<const Event> heldOut) const
{
    if (heldOut.empty()) {
        return fail(ErrorCode::InvalidArgument, "No held-out UBM events");
    }
    Evaluation result;
    std::size_t correct = 0;
    auto end = m_trainingEnd;
    for (const auto& event : heldOut) {
        if (!valid_window(event, end, m_features.dimensions) || std::ranges::find(m_conditionIds, event.conditionId) == m_conditionIds.end()) {
            return fail(ErrorCode::InvalidArgument, "Invalid or overlapping held-out UBM event at sample {}", event.trial.sample);
        }
        std::vector<double> scores(m_conditionIds.size());
        const auto prediction = predict(features, event.trial, scores);
        if (!prediction) {
            return fail(ErrorCode::InvalidArgument, "Invalid or incompatible UBM embedding at sample {}", event.trial.sample);
        }
        result.decisions.push_back({event.trial.sample, event.conditionId, *prediction, std::move(scores)});
        correct += *prediction == event.conditionId;
        end = event.end;
    }
    result.accuracy = static_cast<double>(correct) / static_cast<double>(heldOut.size());
    return result;
}
} // namespace mne::detail
