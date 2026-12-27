//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_ubm_replay.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Offline replay of a frozen Analyze probe on held-out raw events or saved embeddings.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_ubm_replay.h"
#include "scan_ubm_windows.h"
#include "../../common/ubm_event_p.h"
#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/dsp/dsp.h>
#include <mne/io/io.h>
#include <mne/ml/ml.h>
#include <mne/ml/universal_brain_encoder.h>
#include <mne/ml/decoding/universal_brain_probe_p.h>
#ifdef MNE_SCAN_HAS_ONNX
#include <mne/ml/backends/onnx/ml_onnx.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <limits>
#include <optional>
#include <system_error>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace mne;

namespace
{
using Probe = mne::detail::UniversalBrainProbe;

using mne::detail::ubm_event_recipe;
using Clock = std::chrono::steady_clock;

struct RawPaths
{
    const std::string& recording;
    const std::string& model;
    std::optional<int> stride;
};

struct RawReplay
{
    UniversalBrainEncoder encoder;
    UniversalBrainRecording segment;
    InferenceTensor positions;
};

std::int64_t elapsed_ns(Clock::time_point start)
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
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

std::unexpected<CommandError> invalid(std::string message)
{
    return std::unexpected(CommandError{"invalid_params", std::move(message), "Use the unmodified analyze.ubm.decode result and its exported probe, with original integer samples."});
}

std::int64_t original_sample(const JSONValue& value)
{
    return value.is_integer() ? value.to_integer() : -1;
}

std::expected<RawReplay, CommandError> prepare_replay(const RawPaths& paths, const JSONValue& report, std::vector<ScanUBMWindow>& windows)
{
    if (paths.recording != report["recording_id"].to_string()) {
        return invalid("--ubm-raw must match the recording_id used by Analyze.");
    }
    const auto& channels = report["channels"].to_array();
    const auto begin = original_sample(report["held_out"]["begin"]);
    const auto end = original_sample(report["held_out"]["end"]);
    const auto limit = 40000000 / std::ssize(channels);
    const double rate = report["sfreq"].to_double();
    UniversalBrainRecording calibration;
    calibration.device = report["features"]["mne_cpp.device"].to_string() == "eeg" ? UniversalBrainDevice::Eeg : UniversalBrainDevice::Meg;
    if (end - begin > limit || static_cast<double>(end - begin) * calibration.sfreq / rate > static_cast<double>(limit)) {
        return invalid("Held-out interval exceeds 40 million selected channel samples at the original or model rate.");
    }
    const auto modelSamples = Resample::resampledLength(end - begin, ScanUBMWindow::modelRate, rate);
    if (paths.stride) {
        if (const auto planned = add_ubm_grid(windows, begin, end, rate, modelSamples, *paths.stride); !planned) {
            return invalid(planned.error());
        }
    }
    std::error_code error;
    const auto file = path_from_utf8(paths.recording);
    const auto model = path_from_utf8(paths.model);
    if (!std::filesystem::is_regular_file(file, error) || model.extension() != ".onnx" || !std::filesystem::is_regular_file(model, error)) {
        return std::unexpected(CommandError{"io_error", "Expected local recording and .onnx files.", "Check --ubm-raw and --ubm-model."});
    }
    const auto raw = read_raw(file);
    if (!raw) {
        return std::unexpected(CommandError{"io_error", raw.error().what(), "Check --ubm-raw."});
    }
    if (raw->info.sfreq != rate || raw->first_samp != original_sample(report["first_sample"]) || raw->last_samp != original_sample(report["last_sample"])) {
        return invalid("Recording sample rate or first/last sample differs from Analyze.");
    }
    const UniversalBrainPreprocessor processor(calibration.device);
    if (processor.picks(raw->info).size() != channels.size()) {
        return invalid("Recording channel count differs from the training calibration.");
    }
#ifdef MNE_SCAN_HAS_ONNX
    register_onnx_backend();
#endif
    auto encoder = mne::detail::load_ubm_event_encoder(paths.model);
    if (!encoder) {
        return std::unexpected(CommandError{"failed", encoder.error().what(), "Use a Scan build with ONNX Runtime and the original EEG or MEG export."});
    }
    if (encoder->channels() < std::ssize(channels) || mne::detail::ubm_event_features(*encoder, channels) != report["features"].to_object()) {
        return invalid("Encoder capacity, shape or provenance differs from Analyze.");
    }
    calibration.center.resize(std::ssize(channels));
    calibration.scale.resize(std::ssize(channels));
    for (std::size_t i = 0; i < channels.size(); ++i) {
        calibration.channelNames.push_back(channels[i]["name"].to_std_string());
        calibration.center(i) = channels[i]["median"].to_double();
        calibration.scale(i) = channels[i]["iqr_scale"].to_double();
    }
    // prepareSegment checks channel order before reading data. Never fit a scaler on the held-out interval.
    auto segment = processor.prepareSegment(*raw, begin, end, &calibration);
    if (!segment) {
        return invalid(segment.error().what());
    }
    if (paths.stride && (segment->sfreq != ScanUBMWindow::modelRate || segment->data.cols() != modelSamples)) {
        return invalid("Prepared interval differs from the expected 200 Hz model clock.");
    }
    auto positions = segment->channelPositions(1);
    return RawReplay{std::move(*encoder), std::move(*segment), std::move(positions)};
}

CommandOutcome replay(const JSONObject& params, const RawPaths* paths)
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
    if (!identity["dimensions"].is_integer() || !valid_provenance(features) || (paths && features.weights == "synthetic") || !std::ranges::all_of(channels, calibrated) || features.featureId != ubm_event_recipe(channels)) {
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
    const auto& anchors = held["events"].to_array();
    const auto testBegin = previousEnd;
    std::vector<ScanUBMWindow> windows;
    for (const auto& event : anchors) {
        const auto sample = original_sample(event["sample"]);
        if (sample < previousEnd || sample >= stop || sample - previousEnd < beforeSamples || stop - sample < afterSamples ||
            !event["condition_id"].is_integer() || !std::ranges::contains(probe->conditionIds(), event["condition_id"].to_int(-1))) {
            return invalid(std::format("Check held-out event support, anchor and label at sample {}.", sample));
        }
        previousEnd = sample + afterSamples;
        windows.push_back({sample - beforeSamples, sample, previousEnd, windows.size(), 0});
    }

    const bool sliding = paths && paths->stride.has_value();
    std::optional<RawReplay> raw;
    JSONArray encodeTimes;
    std::int64_t prepareTime = 0;
    if (paths) {
        const auto before = Clock::now();
        auto prepared = prepare_replay(*paths, report, windows);
        if (!prepared) {
            return std::unexpected(prepared.error());
        }
        raw.emplace(std::move(*prepared));
        prepareTime = elapsed_ns(before);
    } else if (report["held_out_embeddings"].to_array().size() != anchors.size()) {
        return invalid("Expected one embedding per held-out event.");
    }

    std::vector<double> values(features.dimensions);
    std::vector<double> scores(ids.size());
    JSONArray decisions;
    JSONArray timings;
    JSONArray timeline;
    int correct = 0;
    for (const auto& [begin, sample, end, event, modelBegin] : windows) {
        const auto modelSample = modelBegin + ScanUBMWindow::anchor;
        std::int64_t encodeTime = 0;
        if (raw) {
            const double onset = sliding ? static_cast<double>(modelSample) / ScanUBMWindow::modelRate : static_cast<double>(sample - testBegin) / rate;
            const auto startEncoding = Clock::now();
            auto pooled = mne::detail::encode_ubm_event(raw->encoder, raw->segment, raw->positions, onset);
            if (!pooled) {
                return invalid(std::format("Cannot encode sample {}: {}", sample, pooled.error().what()));
            }
            values = std::move(*pooled);
            encodeTime = elapsed_ns(startEncoding);
        } else {
            const auto i = *event;
            const auto actual = anchors[i]["condition_id"].to_int();
            const auto& row = report["held_out_embeddings"][i];
            const auto& embedding = row["embedding"].to_array();
            if (original_sample(row["begin"]) != begin || original_sample(row["end"]) != end || original_sample(row["sample"]) != sample ||
                !row["condition_id"].is_integer() || row["condition_id"].to_int(-1) != actual || embedding.size() != values.size()) {
                return invalid(std::format("Check support, anchor, label and embedding width for held-out event {}.", i + 1));
            }
            std::ranges::transform(embedding, values.begin(), [](const JSONValue& value) { return value.to_double(); });
        }
        const auto before = Clock::now();
        const auto prediction = probe->predict(features, {sample, values}, scores);
        const auto elapsed = elapsed_ns(before);
        if (!prediction) {
            return invalid(std::format("Unusable embedding or score at sample {}.", sample));
        }
        JSONArray odds;
        for (const double score : scores) {
            odds.append(score);
        }
        JSONObject row{{"begin", begin}, {"sample", sample}, {"end", end}, {"onset_s", static_cast<double>(sample - first) / rate}, {"predicted", *prediction}, {"scores", std::move(odds)}};
        if (event) {
            const auto actual = anchors[*event]["condition_id"].to_int();
            correct += *prediction == actual;
            row.insert("actual", actual);
            decisions.append(row);
            timings.append(elapsed);
            if (raw) {
                encodeTimes.append(encodeTime);
            }
        }
        if (sliding) {
            row.insert("model_begin", modelBegin);
            row.insert("model_sample", modelSample);
            row.insert("model_end", modelBegin + ScanUBMWindow::length);
            row.insert("on_grid", modelBegin % *paths->stride == 0);
            row.insert("scored", event.has_value());
            row.insert("encode_ns", encodeTime);
            row.insert("predict_ns", elapsed);
            timeline.append(std::move(row));
        }
    }
    JSONObject result{{"mode", raw ? "offline_raw" : "offline_embeddings"},
                      {"recording_id", recording},
                      {"features", identity},
                      {"condition_ids", ids},
                      {"training_end", boundary},
                      {"shrinkage", report["shrinkage"]},
                      {"sfreq", rate},
                      {"first_sample", first},
                      {"last_sample", last},
                      {"accuracy", static_cast<double>(correct) / static_cast<double>(anchors.size())},
                      {"decisions", std::move(decisions)},
                      {"predict_ns", std::move(timings)}};
    if (raw) {
        result.insert("prepare_ns", prepareTime);
        result.insert("encode_ns", std::move(encodeTimes));
    }
    if (sliding) {
        result["mode"] = "offline_raw_sliding";
        result.insert("causal", false);
        result.insert("limitations", "Offline only: six seconds of future context and noncausal held-out preprocessing. Timings are not live or physical latency.");
        result.insert("held_out_begin", testBegin);
        result.insert("held_out_end", stop);
        result.insert("model_sfreq", ScanUBMWindow::modelRate);
        result.insert("model_samples", static_cast<std::int64_t>(raw->segment.data.cols()));
        result.insert("stride_samples", *paths->stride);
        result.insert("windows", std::move(timeline));
    }
    return result;
}

JSONObject synthetic_example()
{
    const JSONArray channels{JSONObject{{"name", "MEG 001"}, {"median", 0}, {"iqr_scale", 1}}};
    const JSONObject identity{{"model_id", "synthetic-meg"}, {"mne_cpp.device", "meg"}, {"mne_cpp.weights", "synthetic"}, {"mne_cpp.weights_licence", "none (synthetic)"}, {"mne_cpp.weights_sha256", ""}, {"mne_cpp.attribution", ""}, {"feature_id", ubm_event_recipe(channels)}, {"dimensions", 1}};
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

struct ReplaySchemas
{
    JSONObject params;
    JSONObject result;
};

ReplaySchemas replay_schemas(bool fromRaw, bool sliding = false)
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
    if (!fromRaw) {
        report.insert("held_out_embeddings", array_of(row, 1, 256));
    }
    const JSONObject prediction{{"begin", sample}, {"end", sample}, {"sample", sample}, {"onset_s", number}, {"actual", condition}, {"predicted", condition}, {"scores", array_of(number, 2, 16)}};
    auto result = clock;
    const auto mode = sliding ? "offline_raw_sliding" : (fromRaw ? "offline_raw" : "offline_embeddings");
    result.insert("mode", JSONObject{{"type", "string"}, {"enum", JSONArray{mode}}});
    if (sliding) {
        auto fields = prediction;
        fields.remove("actual");
        for (const auto* name : {"model_begin", "model_sample", "model_end", "encode_ns", "predict_ns"}) {
            fields.insert(name, sample);
        }
        fields.insert("scored", JSONObject{{"type", "boolean"}});
        fields.insert("on_grid", JSONObject{{"type", "boolean"}});
        auto window = required_object(fields);
        fields.insert("actual", condition);
        window["properties"] = fields;
        result.insert("windows", array_of(window, 1, ScanUBMWindow::maximum));
        result.insert("causal", JSONObject{{"type", "boolean"}, {"enum", JSONArray{false}}});
        result.insert("limitations", text);
        for (const auto* name : {"held_out_begin", "held_out_end", "model_sfreq", "model_samples", "stride_samples"}) {
            result.insert(name, sample);
        }
    }
    const auto decision = required_object(prediction);
    if (fromRaw) {
        result.insert("prepare_ns", sample);
        result.insert("encode_ns", array_of(sample, 1, 256));
    }
    result.insert("accuracy", JSONObject{{"type", "number"}, {"minimum", 0}, {"maximum", 1}});
    result.insert("decisions", array_of(decision, 1, 256));
    result.insert("predict_ns", array_of(sample, 1, 256));
    return {required_object(JSONObject{{"probe", required_object(probe)}, {"report", required_object(report, true)}}), required_object(result)};
}
} // namespace

//=============================================================================================================

CommandOutcome mne::scan_replay_raw_ubm(const JSONObject& params, const std::string& raw, const std::string& model, std::optional<int> strideSamples)
{
    const auto schemas = replay_schemas(true, strideSamples.has_value());
    if (const auto problems = check_json_schema(params, schemas.params); !problems.empty()) {
        return invalid(problems.front());
    }
    const RawPaths paths{raw, model, strideSamples};
    auto outcome = replay(params, &paths);
    if (outcome) {
        if (const auto problems = check_json_schema(*outcome, schemas.result); !problems.empty()) {
            return std::unexpected(CommandError{"failed", problems.front(), "Check the raw replay result."});
        }
    }
    return outcome;
}

//=============================================================================================================

CommandEntry mne::scan_ubm_replay_command()
{
    CommandEntry entry;
    entry.id = "scan.ubm.replay";
    entry.label = "Replay held-out UBM embeddings";
    entry.group = "Decoding";
    entry.description = "Score the held_out_embeddings of an analyze.ubm.decode report with its frozen probe (both JSON objects). Original samples, onset_s from first_sample, log odds in condition_ids order. predict_ns times only the offline probe calls, not encoding, streaming or physical latency.";
    auto schemas = replay_schemas(false);
    entry.params = std::move(schemas.params);
    entry.result = std::move(schemas.result);
    entry.examples = {synthetic_example()};
    entry.handler = [](const JSONObject& params) {
        return replay(params, nullptr);
    };
    return entry;
}
