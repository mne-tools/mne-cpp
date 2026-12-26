//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_ubm_replay.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Replay a frozen Analyze probe on held-out event embeddings, without a stream or encoder.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_ubm_replay.h"
#include <mne/base/base.h>
#include <mne/ml/decoding/universal_brain_probe_p.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace mne;

namespace
{
using Probe = mne::detail::UniversalBrainProbe;

std::string recipe(const JSONArray& channels)
{
    return "mne-cpp.ubm-event-mean/1:" + to_hex(SHA256::hash(JSONDocument(channels).to_json(JSONDocument::Compact)));
}

bool valid_provenance(const Probe::Features& features)
{
    if (features.weights == "synthetic") {
        return features.modelId == "synthetic-" + features.modality && features.weightsLicence == "none (synthetic)" && features.weightsSha256.empty() && features.attribution.empty();
    }
    if (!features.modelId.ends_with("-" + features.modality)) {
        return false;
    }
    const auto model = features.modelId.substr(0, features.modelId.size() - features.modality.size() - 1);
    if (model != "universal-brain-xtiny" && model != "universal-brain-tiny" && model != "universal-brain-small" && model != "universal-brain-base") {
        return false;
    }
    constexpr std::string_view prefix = "random initialisation, seed ";
    if (features.weights.starts_with(prefix)) {
        const auto seed = std::string_view(features.weights).substr(prefix.size());
        return !seed.empty() && seed.find_first_not_of("0123456789") == std::string_view::npos && features.weightsLicence == "none (random initialisation)" && features.weightsSha256.empty() && features.attribution.empty();
    }
    // fromJson also checks the released digest and attribution against the frozen identity.
    return features.weights == "release facebook/" + model && features.weightsLicence == "CC-BY-NC-4.0";
}

CommandOutcome invalid(std::string message)
{
    return std::unexpected(CommandError{"invalid_params", std::move(message), "Use the unmodified analyze.ubm.decode result and its exported probe, with original integer samples."});
}

std::int64_t original_sample(const JSONValue& value)
{
    return value.is_integer() ? value.to_integer() : -1;
}

CommandOutcome replay(const JSONObject& params)
{
    const auto& report = params["report"];
    const auto& frozen = params["probe"];
    const auto& identity = report["features"];
    const Probe::Features features{identity["model_id"].to_std_string(), identity["mne_cpp.device"].to_std_string(), identity["mne_cpp.weights"].to_std_string(),
                                   identity["mne_cpp.weights_licence"].to_std_string(), identity["mne_cpp.weights_sha256"].to_std_string(), identity["mne_cpp.attribution"].to_std_string(),
                                   identity["feature_id"].to_std_string(), static_cast<std::size_t>(identity["dimensions"].to_int())};
    const auto recording = report["recording_id"].to_string();
    if (recording.size() > 4096 || recording.find_first_not_of(" \t\r\n") == std::string_view::npos || recording.contains('\0') || !is_utf8(recording)) {
        return invalid("Missing or invalid recording_id.");
    }
    const auto& channels = report["channels"].to_array();
    const auto calibrated = [](const JSONValue& channel) {
        return !channel["name"].to_string().empty() && std::isfinite(channel["median"].to_double()) && std::isfinite(channel["iqr_scale"].to_double());
    };
    if (!identity["dimensions"].is_integer() || !valid_provenance(features) || !std::ranges::all_of(channels, calibrated) || features.featureId != recipe(channels)) {
        return invalid("Invalid encoder provenance or channel calibration.");
    }
    const auto& ids = report["condition_ids"].to_array();
    const auto boundary = original_sample(report["training_end"]);
    if (identity != frozen["features"] || !frozen["features"]["dimensions"].is_integer() || ids != frozen["condition_ids"].to_array() ||
        !std::ranges::all_of(ids, &JSONValue::is_integer) || !std::ranges::all_of(frozen["condition_ids"].to_array(), &JSONValue::is_integer) ||
        report["shrinkage"] != frozen["shrinkage"] || boundary != original_sample(frozen["training_end"])) {
        return invalid("Probe identity, class order or training metadata differ from the report.");
    }
    const auto probe = Probe::fromJson(JSONDocument(frozen.to_object()).to_json(JSONDocument::Compact), features);
    if (!probe) {
        return invalid(probe.error().what());
    }

    const double rate = report["sfreq"].to_double();
    const auto first = original_sample(report["first_sample"]);
    const auto last = original_sample(report["last_sample"]);
    const auto start = original_sample(report["training"]["begin"]);
    const auto& held = report["held_out"];
    auto previousEnd = original_sample(held["begin"]);
    const auto stop = original_sample(held["end"]);
    if (first < 0 || first > start || start >= boundary || boundary != original_sample(report["training"]["end"]) || boundary > previousEnd ||
        previousEnd >= stop || stop - 1 > last || !std::isfinite(rate) || rate <= 0 || rate > static_cast<double>(stop - previousEnd) / 8.0 ||
        !std::isfinite(static_cast<double>(last - first) / rate)) {
        return invalid("Invalid recording clock, training boundary or held-out interval.");
    }
    // Analyze rounds each side of the eight-second context outwards on the original clock.
    const auto beforeSamples = static_cast<std::int64_t>(std::ceil(2 * rate));
    const auto afterSamples = static_cast<std::int64_t>(std::ceil(6 * rate));
    const auto& rows = report["held_out_embeddings"].to_array();
    const auto& anchors = held["events"].to_array();
    if (rows.size() != anchors.size()) {
        return invalid("Expected one embedding per held-out event.");
    }

    std::vector<double> values(features.dimensions);
    std::vector<double> scores(ids.size());
    JSONArray decisions;
    JSONArray timings;
    int correct = 0;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto& row = rows[i];
        const auto begin = original_sample(row["begin"]);
        const auto sample = original_sample(row["sample"]);
        const auto end = original_sample(row["end"]);
        const auto actual = row["condition_id"].to_int(-1);
        const auto& embedding = row["embedding"].to_array();
        if (begin < previousEnd || sample < begin || sample >= end || end > stop || sample - begin != beforeSamples || end - sample != afterSamples ||
            sample != original_sample(anchors[i]["sample"]) || !row["condition_id"].is_integer() || !anchors[i]["condition_id"].is_integer() ||
            actual != anchors[i]["condition_id"].to_int(-1) || !std::ranges::contains(probe->conditionIds(), actual) || embedding.size() != values.size()) {
            return invalid(std::format("Check support, anchor, label and embedding width for held-out event {}.", i + 1));
        }
        previousEnd = end;
        std::ranges::transform(embedding, values.begin(), [](const JSONValue& value) { return value.to_double(); });
        const auto before = std::chrono::steady_clock::now();
        const auto prediction = probe->predict(features, {sample, values}, scores);
        const auto elapsed = std::chrono::steady_clock::now() - before;
        if (!prediction) {
            return invalid(std::format("Unusable embedding or score at sample {}.", sample));
        }
        timings.append(std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count());
        correct += *prediction == actual;
        JSONArray odds;
        for (const double score : scores) {
            odds.append(score);
        }
        decisions.append(JSONObject{{"begin", begin}, {"sample", sample}, {"end", end}, {"onset_s", static_cast<double>(sample - first) / rate}, {"actual", actual}, {"predicted", *prediction}, {"scores", std::move(odds)}});
    }
    return JSONObject{{"mode", "offline_embeddings"},
                      {"recording_id", recording},
                      {"features", identity},
                      {"condition_ids", ids},
                      {"training_end", boundary},
                      {"shrinkage", report["shrinkage"]},
                      {"sfreq", rate},
                      {"first_sample", first},
                      {"last_sample", last},
                      {"accuracy", static_cast<double>(correct) / static_cast<double>(rows.size())},
                      {"decisions", std::move(decisions)},
                      {"predict_ns", std::move(timings)}};
}

JSONObject synthetic_example()
{
    const JSONArray channels{JSONObject{{"name", "MEG 001"}, {"median", 0}, {"iqr_scale", 1}}};
    const JSONObject identity{{"model_id", "synthetic-meg"}, {"mne_cpp.device", "meg"}, {"mne_cpp.weights", "synthetic"}, {"mne_cpp.weights_licence", "none (synthetic)"}, {"mne_cpp.weights_sha256", ""}, {"mne_cpp.attribution", ""}, {"feature_id", recipe(channels)}, {"dimensions", 1}};
    const JSONArray ids{41, 7, 13, 5};
    const JSONObject probe{{"schema", "mne-cpp.ubm-linear-probe/1"}, {"features", identity}, {"condition_ids", ids}, {"training_end", 1080}, {"shrinkage", 0.1}, {"origin", JSONArray{0}}, {"weights", JSONArray{4, -4, 8}}, {"bias", JSONArray{0, -8, -8, -32}}};
    JSONArray events;
    JSONArray rows;
    const auto add = [&](int sample, int id, int value) {
        events.append(JSONObject{{"sample", sample}, {"condition_id", id}});
        rows.append(JSONObject{{"begin", sample - 21}, {"sample", sample}, {"end", sample + 62}, {"condition_id", id}, {"embedding", JSONArray{value}}});
    };
    add(1101, 41, 2);
    add(1184, 7, 3);
    add(1267, 13, -3);
    add(1350, 5, 5);
    const JSONObject report{{"recording_id", "synthetic-1"}, {"features", identity}, {"condition_ids", ids}, {"training_end", 1080}, {"shrinkage", 0.1}, {"sfreq", 10.25}, {"first_sample", 100}, {"last_sample", 1411}, {"channels", channels}, {"training", JSONObject{{"begin", 100}, {"end", 1080}}}, {"held_out", JSONObject{{"begin", 1080}, {"end", 1412}, {"events", events}}}, {"held_out_embeddings", rows}};
    return JSONObject{{"probe", probe}, {"report", report}};
}

JSONObject required_object(const JSONObject& fields, bool extra = false)
{
    return JSONObject{{"type", "object"}, {"properties", fields}, {"required", JSONArray::from_string_list(fields.keys())}, {"additionalProperties", extra}};
}

JSONObject array_of(const JSONObject& items, int minimum, int maximum)
{
    return JSONObject{{"type", "array"}, {"items", items}, {"minItems", minimum}, {"maxItems", maximum}};
}
} // namespace

//=============================================================================================================

CommandEntry mne::scan_ubm_replay_command()
{
    const JSONObject text{{"type", "string"}};
    const JSONObject number{{"type", "number"}};
    const JSONObject sample{{"type", "integer"}, {"minimum", 0}};
    const JSONObject condition{{"type", "integer"}, {"minimum", 0}, {"maximum", std::numeric_limits<int>::max()}};
    const auto features = required_object(JSONObject{{"model_id", text}, {"mne_cpp.device", text}, {"mne_cpp.weights", text}, {"mne_cpp.weights_licence", text}, {"mne_cpp.weights_sha256", text}, {"mne_cpp.attribution", text}, {"feature_id", text}, {"dimensions", JSONObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 768}}}});
    const JSONObject calibration{{"features", features}, {"condition_ids", array_of(condition, 2, 16)}, {"training_end", sample}, {"shrinkage", number}};
    auto probe = calibration;
    probe.insert("schema", text);
    probe.insert("origin", array_of(number, 1, 768));
    probe.insert("weights", array_of(number, 1, 768 * 15));
    probe.insert("bias", array_of(number, 2, 16));
    auto clock = calibration;
    clock.insert("recording_id", text);
    clock.insert("first_sample", sample);
    clock.insert("last_sample", sample);
    clock.insert("sfreq", JSONObject{{"type", "number"}, {"exclusiveMinimum", 0}});
    const auto channel = required_object(JSONObject{{"name", text}, {"median", number}, {"iqr_scale", JSONObject{{"type", "number"}, {"exclusiveMinimum", 0}}}});
    const auto anchor = required_object(JSONObject{{"sample", sample}, {"condition_id", condition}});
    auto row = required_object(JSONObject{{"begin", sample}, {"end", sample}, {"sample", sample}, {"condition_id", condition}, {"embedding", array_of(number, 1, 768)}});
    auto properties = row["properties"].to_object();
    properties.insert("valid", JSONObject{{"type", "boolean"}, {"enum", JSONArray{true}}});
    row["properties"] = std::move(properties);
    auto report = clock;
    report.insert("channels", array_of(channel, 1, 306));
    report.insert("training", required_object(JSONObject{{"begin", sample}, {"end", sample}}, true));
    report.insert("held_out", required_object(JSONObject{{"begin", sample}, {"end", sample}, {"events", array_of(anchor, 1, 256)}}));
    report.insert("held_out_embeddings", array_of(row, 1, 256));
    const auto decision = required_object(JSONObject{{"begin", sample}, {"end", sample}, {"sample", sample}, {"onset_s", number}, {"actual", condition}, {"predicted", condition}, {"scores", array_of(number, 2, 16)}});
    auto result = clock;
    result.insert("mode", JSONObject{{"type", "string"}, {"enum", JSONArray{"offline_embeddings"}}});
    result.insert("accuracy", JSONObject{{"type", "number"}, {"minimum", 0}, {"maximum", 1}});
    result.insert("decisions", array_of(decision, 1, 256));
    result.insert("predict_ns", array_of(sample, 1, 256));
    CommandEntry entry;
    entry.id = "scan.ubm.replay";
    entry.label = "Replay held-out UBM embeddings";
    entry.group = "Decoding";
    entry.description = "Score the held_out_embeddings of an analyze.ubm.decode report with its frozen probe (both JSON objects). Original samples, onset_s from first_sample, log odds in condition_ids order. predict_ns times only the offline probe calls, not encoding, streaming or physical latency.";
    entry.params = required_object(JSONObject{{"probe", required_object(probe)}, {"report", required_object(report, true)}});
    entry.result = required_object(result);
    entry.examples = {synthetic_example()};
    entry.handler = replay;
    return entry;
}
