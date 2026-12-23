//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_ubm_probe.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Fit, evaluate and export a private probe from two chronological sets of pooled event embeddings.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_ubm_probe.h"
#include "analyze_schema.h"

#include <mne/ml/decoding/universal_brain_probe_p.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <fstream>
#include <limits>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

using namespace mne;

namespace
{
using Probe = mne::detail::UniversalBrainProbe;

JSONObject required_object(const JSONObject& properties)
{
    return analyze_object_schema(properties, properties.keys());
}

JSONObject array_schema(const JSONObject& items, int minimum, int maximum)
{
    return JSONObject{{"type", "array"}, {"items", items}, {"minItems", minimum}, {"maxItems", maximum}};
}

Probe::Features features_of(const JSONValue& identity)
{
    const auto& width = identity["dimensions"];
    return {identity["model_id"].to_std_string(), identity["mne_cpp.device"].to_std_string(), identity["mne_cpp.weights"].to_std_string(),
            identity["mne_cpp.weights_licence"].to_std_string(), identity["mne_cpp.weights_sha256"].to_std_string(), identity["mne_cpp.attribution"].to_std_string(),
            identity["feature_id"].to_std_string(), width.is_integer() ? static_cast<std::size_t>(width.to_int()) : 0};
}

JSONObject synthetic_example()
{
    const JSONObject features{{"model_id", "synthetic-meg"}, {"mne_cpp.device", "meg"}, {"mne_cpp.weights", "synthetic"}, {"mne_cpp.weights_licence", "none (synthetic)"}, {"mne_cpp.weights_sha256", ""}, {"mne_cpp.attribution", ""}, {"feature_id", "mean-v1"}, {"dimensions", 1}};
    const auto split = [&features](const JSONArray& rows) {
        return JSONObject{{"recording_id", "synthetic-1"}, {"features", features}, {"events", rows}};
    };
    const auto event = [](int begin, int condition, int value) {
        return JSONObject{{"begin", begin}, {"end", begin + 10}, {"sample", begin + 2}, {"condition_id", condition}, {"embedding", JSONArray{value}}};
    };
    return JSONObject{{"training", split({event(0, 41, -1), event(10, 7, 3), event(20, 41, 1), event(30, 7, 5)})},
                      {"held_out", split({event(40, 41, 0), event(50, 7, 1)})},
                      {"condition_ids", JSONArray{41, 7}},
                      {"file", "synthetic-probe.json"}};
}

// Each Trial borrows its row until fit/evaluate finishes. Never convert a floating-point anchor back to a sample.
struct EventSet
{
    std::vector<std::vector<double>> embeddings;
    std::vector<Probe::Event> events;

    explicit EventSet(const JSONArray& rows)
    {
        embeddings.reserve(rows.size());
        events.reserve(rows.size());
        for (const auto& row : rows) {
            auto& values = embeddings.emplace_back();
            const auto& embedding = row["embedding"].to_array();
            values.reserve(embedding.size());
            for (const auto& value : embedding) {
                values.push_back(value.to_double());
            }
            const auto sample = [](const JSONValue& value) {
                return value.is_integer() ? value.to_integer() : -1;
            };
            events.push_back({sample(row["begin"]), sample(row["end"]), row["condition_id"].to_int(-1), {sample(row["sample"]), values, row["valid"].to_bool(true)}});
        }
    }
};

CommandOutcome fit_evaluate_export(const JSONObject& params)
{
    const auto& train = params["training"];
    const auto& test = params["held_out"];
    const auto recording = train["recording_id"].to_string();
    if (recording.size() > 4096 || recording.find_first_not_of(" \t\r\n") == std::string_view::npos || recording.contains('\0') ||
        !is_utf8(recording) || recording != test["recording_id"].to_string()) {
        return std::unexpected(CommandError{"invalid_params", "Missing or mismatched recording identity", "Give the same recording_id and original sample clock in both splits."});
    }
    const auto path = params["file"].to_string();
    if (path.size() > 4096 || path.contains('\0') || !is_utf8(path) || path_from_utf8(path).extension() != ".json") {
        return std::unexpected(CommandError{"invalid_params", "Invalid probe destination", "Give an explicit .json output file."});
    }
    std::vector<int> ids;
    for (const auto& id : params["condition_ids"].to_array()) {
        ids.push_back(id.to_int(-1));
    }
    const EventSet training(train["events"].to_array());
    const double shrinkage = params["shrinkage"].to_double();
    const auto probe = Probe::fit(features_of(train["features"]), ids, training.events, shrinkage);
    if (!probe) {
        return std::unexpected(analyze_error_of(probe.error()));
    }
    const EventSet heldOut(test["events"].to_array());
    const auto evaluation = probe->evaluate(features_of(test["features"]), heldOut.events);
    if (!evaluation) {
        return std::unexpected(analyze_error_of(evaluation.error()));
    }

    JSONArray decisions;
    for (const auto& decision : evaluation->decisions) {
        JSONArray scores;
        scores.reserve(decision.scores.size());
        for (double score : decision.scores) {
            const JSONValue value(score);
            scores.append(value);
        }
        decisions.append(JSONObject{{"sample", decision.sample}, {"actual", decision.actual}, {"predicted", decision.predicted}, {"scores", std::move(scores)}});
    }
    // No directories or files until both splits have passed. Reserve new destinations exclusively even after the existence check.
    const auto file = analyze_output_file(params, {});
    if (!file) {
        return std::unexpected(file.error());
    }
    std::error_code error;
    const auto status = std::filesystem::symlink_status(*file, error);
    if (status.type() != std::filesystem::file_type::not_found && !std::filesystem::is_regular_file(status)) {
        return std::unexpected(CommandError{"io_error", "Not a regular probe destination", "Give a new file or a regular file, not a link."});
    }
    const auto bytes = probe->toJson();
    const bool overwrite = params["overwrite"].to_bool();
    std::ofstream output(*file, std::ios::binary | (overwrite ? std::ios::trunc : std::ios::noreplace));
    output << bytes;
    output.close();
    if (!output) {
        return std::unexpected(CommandError{"io_error", "Could not write the frozen probe", "Choose a writable .json output file."});
    }
    JSONArray anchors;
    for (const auto& event : training.events) {
        anchors.append(JSONObject{{"sample", event.trial.sample}, {"condition_id", event.conditionId}});
    }
    return JSONObject{{"file", path},
                      {"recording_id", recording},
                      {"features", train["features"]},
                      {"condition_ids", params["condition_ids"]},
                      {"shrinkage", shrinkage},
                      {"training_events", std::move(anchors)},
                      {"training_end", training.events.back().end},
                      {"accuracy", evaluation->accuracy},
                      {"decisions", std::move(decisions)}};
}
} // namespace

//=============================================================================================================

CommandEntry mne::analyze_ubm_probe_command()
{
    constexpr int maxEvents = 256;
    const JSONObject text{{"type", "string"}, {"description", "UTF-8, at most 4096 bytes."}};
    const JSONObject number{{"type", "number"}};
    const JSONObject sample{{"type", "integer"}, {"minimum", 0}, {"description", "Original sample (signed 64-bit integer literal)."}};
    const JSONObject condition{{"type", "integer"}, {"minimum", 0}, {"maximum", std::numeric_limits<int>::max()}};
    const auto ids = array_schema(condition, 2, 16);
    const auto features = required_object(JSONObject{{"model_id", text},
                                                     {"mne_cpp.device", analyze_enum_schema({"eeg", "meg"}, "Encoder modality.")},
                                                     {"mne_cpp.weights", text},
                                                     {"mne_cpp.weights_licence", text},
                                                     {"mne_cpp.weights_sha256", text},
                                                     {"mne_cpp.attribution", text},
                                                     {"feature_id", text},
                                                     {"dimensions", JSONObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 768}}}});
    const auto event = analyze_object_schema(JSONObject{{"begin", sample},
                                                        {"end", sample},
                                                        {"sample", sample},
                                                        {"condition_id", condition},
                                                        {"embedding", array_schema(number, 1, 768)},
                                                        {"valid", analyze_bool_property("Valid", "False rejects the entire split.", true)}},
                                             {"begin", "end", "sample", "condition_id", "embedding"});
    const auto split = required_object(JSONObject{{"recording_id", text}, {"features", features}, {"events", array_schema(event, 1, maxEvents)}});
    const auto anchor = required_object(JSONObject{{"sample", sample}, {"condition_id", condition}});
    const auto decision = required_object(JSONObject{{"sample", sample}, {"actual", condition}, {"predicted", condition}, {"scores", array_schema(number, 2, 16)}});
    CommandEntry entry;
    entry.id = "analyze.ubm.probe";
    entry.label = "Train and export a probe";
    entry.group = "Decoding";
    entry.description = "Fits shrinkage LDA on supplied pooled embeddings, evaluates later disjoint events of the same recording and writes the frozen probe. "
                        "Give full input support [begin, end) in original samples. Scores are log odds relative to the first condition in condition_ids order.";
    entry.params = analyze_object_schema(JSONObject{{"training", split},
                                                    {"held_out", split},
                                                    {"condition_ids", ids},
                                                    {"shrinkage", JSONObject{{"type", "number"}, {"exclusiveMinimum", 0}, {"maximum", 1}, {"default", 0.1}}},
                                                    {"file", JSONObject{{"type", "string"}, {"description", "Destination .json for the frozen probe."}}},
                                                    {"overwrite", analyze_overwrite_property()}},
                                         {"training", "held_out", "condition_ids", "file"});
    entry.result = required_object(JSONObject{{"file", text},
                                              {"recording_id", text},
                                              {"features", features},
                                              {"condition_ids", ids},
                                              {"shrinkage", number},
                                              {"training_events", array_schema(anchor, 1, maxEvents)},
                                              {"training_end", sample},
                                              {"accuracy", JSONObject{{"type", "number"}, {"minimum", 0}, {"maximum", 1}}},
                                              {"decisions", array_schema(decision, 1, maxEvents)}});
    entry.effects = EffectWriteFile;
    entry.examples = {synthetic_example()};
    entry.handler = fit_evaluate_export;
    return entry;
}
