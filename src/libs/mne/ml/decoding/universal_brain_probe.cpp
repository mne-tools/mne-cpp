//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     universal_brain_probe.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Calibration, evaluation, scoring and JSON interchange of the Universal Brain Model probe.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "universal_brain_probe_p.h"
#include <mne/base/json.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <utility>

namespace mne::detail
{
namespace
{
constexpr std::string_view schema = "mne-cpp.ubm-linear-probe/1";
constexpr std::size_t maxConditions = 16;

bool valid_text(std::string_view text)
{
    return text.size() <= 4096 && text.find_first_not_of(" \t\r\n") != std::string_view::npos && !text.contains('\0') && is_utf8(text);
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
    return ids.size() >= 2 && ids.size() <= maxConditions && std::ranges::all_of(ids, [ids](int id) { return id >= 0 && std::ranges::count(ids, id) == 1; });
}

bool valid_window(const UniversalBrainProbe::Event& event, std::int64_t previousEnd, std::size_t dimensions)
{
    return previousEnd <= event.begin && event.begin <= event.trial.sample && event.trial.sample < event.end && event.trial.features.size() == dimensions;
}

JSONObject feature_identity(const UniversalBrainProbe::Features& features)
{
    return JSONObject{{"model_id", features.modelId},
                      {"mne_cpp.device", features.modality},
                      {"mne_cpp.weights", features.weights},
                      {"mne_cpp.weights_licence", features.weightsLicence},
                      {"mne_cpp.weights_sha256", features.weightsSha256},
                      {"mne_cpp.attribution", features.attribution},
                      {"feature_id", features.featureId},
                      {"dimensions", static_cast<int>(features.dimensions)}};
}

JSONArray coefficients(std::span<const double> values)
{
    JSONArray array;
    array.reserve(values.size());
    for (double value : values) {
        const JSONValue coefficient(value);
        array.append(coefficient);
    }
    return array;
}

bool read_coefficients(const JSONArray& array, std::span<double> values)
{
    if (array.size() != values.size()) {
        return false;
    }
    for (std::size_t i = 0; i < array.size(); ++i) {
        if (!array[i].is_double() || !std::isfinite(array[i].to_double())) {
            return false;
        }
        values[i] = array[i].to_double();
    }
    return true;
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
    probe.m_shrinkage = shrinkage;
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

std::string UniversalBrainProbe::toJson() const
{
    JSONArray ids;
    for (int id : m_conditionIds) {
        const JSONValue condition(id);
        ids.append(condition);
    }
    // The weight columns follow condition_ids[1:] and are contiguous in column-major storage.
    const auto& [origin, weights, bias] = m_discriminant;
    JSONObject object{{"schema", schema},
                      {"features", feature_identity(m_features)},
                      {"condition_ids", ids},
                      {"training_end", m_trainingEnd},
                      {"shrinkage", m_shrinkage},
                      {"origin", coefficients(origin.view())},
                      {"weights", coefficients({weights.data_handle(), weights.size()})},
                      {"bias", coefficients(bias.view())}};
    return JSONDocument(std::move(object)).to_json(JSONDocument::Compact);
}

Expected<UniversalBrainProbe> UniversalBrainProbe::fromJson(std::string_view json, const Features& expected)
{
    // Even at maximum width and class count, a compact export with escaped metadata fits in 1 MiB.
    if (json.size() > 1024 * 1024 || !valid_features(expected)) {
        return fail(ErrorCode::Format, "Oversized UBM probe or invalid feature identity");
    }
    const auto document = JSONDocument::from_json(json);
    const auto& object = document.object();
    const auto& identity = object["features"].to_object();
    if (object["schema"].to_string() != schema || !identity["dimensions"].is_integer() || identity != feature_identity(expected)) {
        return fail(ErrorCode::Format, "Invalid UBM probe schema or incompatible feature identity");
    }
    UniversalBrainProbe probe;
    probe.m_features = expected;
    probe.m_trainingEnd = object["training_end"].to_integer();
    probe.m_shrinkage = object["shrinkage"].to_double();
    const auto& ids = object["condition_ids"].to_array();
    if (!object["training_end"].is_integer() || probe.m_trainingEnd <= 0 || !(probe.m_shrinkage > 0.0 && probe.m_shrinkage <= 1.0) || ids.size() > maxConditions) {
        return fail(ErrorCode::Format, "Invalid UBM probe calibration metadata");
    }
    for (const auto& id : ids) {
        probe.m_conditionIds.push_back(id.is_integer() ? id.to_int(-1) : -1);
    }
    if (!valid_conditions(probe.m_conditionIds)) {
        return fail(ErrorCode::Format, "Invalid UBM probe condition IDs");
    }
    auto& [origin, weights, bias] = probe.m_discriminant;
    origin = Vector<double>(expected.dimensions);
    weights = Matrix<double>(expected.dimensions, ids.size() - 1);
    bias = Vector<double>(ids.size());
    if (!read_coefficients(object["origin"].to_array(), origin.view()) || !read_coefficients(object["weights"].to_array(), {weights.data_handle(), weights.size()}) ||
        !read_coefficients(object["bias"].to_array(), bias.view()) || bias[0] != 0.0) {
        return fail(ErrorCode::Format, "Invalid UBM probe discriminant");
    }
    return probe;
}
} // namespace mne::detail
