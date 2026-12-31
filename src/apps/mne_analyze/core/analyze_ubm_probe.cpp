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
#include "../../common/ubm_event_p.h"

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/dsp/dsp.h>
#include <mne/io/io.h>
#include <mne/ml/ml.h>
#include <mne/ml/universal_brain_encoder.h>
#include <mne/ml/decoding/universal_brain_probe_p.h>
#ifdef MNE_ANALYZE_HAS_ONNX
#include <mne/ml/backends/onnx/ml_onnx.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <format>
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

CommandOutcome fit_evaluate_export(const JSONObject& params, std::int64_t trainingEnd = 0)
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
    EventSet training(train["events"].to_array());
    if (trainingEnd > 0 && !training.events.empty()) {
        // The training filter and robust scaler saw the entire interval, including its last samples.
        training.events.back().end = std::max(training.events.back().end, trainingEnd);
    }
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
            scores.append(score);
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
    entry.handler = [](const JSONObject& params) {
        return fit_evaluate_export(params);
    };
    return entry;
}

namespace
{
CommandError invalid_decode(std::string message)
{
    return {"invalid_params", std::move(message), "Use absolute integer samples, disjoint training and held-out intervals, and one 8 s window per event (2 s before and 6 s after)."};
}

std::int64_t original_sample(const JSONValue& value)
{
    return value.is_integer() ? value.to_integer() : -1;
}

std::expected<JSONArray, CommandError> encode_events(UniversalBrainEncoder& encoder, const UniversalBrainRecording& recording,
                                                     const JSONValue& interval, double rate, int feature = -1, JSONArray* maps = nullptr)
{
    const auto start = original_sample(interval["begin"]);
    const auto stop = original_sample(interval["end"]);
    const auto positions = recording.channelPositions(1);
    auto previousEnd = start;
    JSONArray events;
    for (const auto& event : interval["events"].to_array()) {
        const auto sample = original_sample(event["sample"]);
        if (sample < start || sample >= stop || !event["condition_id"].is_integer()) {
            return std::unexpected(invalid_decode("Event anchor or condition ID is invalid for its interval."));
        }
        const auto begin = sample - static_cast<std::int64_t>(std::ceil(2.0 * rate));
        const auto end = sample + static_cast<std::int64_t>(std::ceil(6.0 * rate));
        if (begin < previousEnd || end > stop) {
            return std::unexpected(invalid_decode(std::format("Overlapping or incomplete encoder window at sample {}.", sample)));
        }
        previousEnd = end;
        const double onset = static_cast<double>(sample - start) / rate;
        const auto tokens = mne::detail::ubm_event_tokens(encoder, recording, positions, onset);
        if (!tokens) {
            return std::unexpected(analyze_error_of(tokens.error()));
        }
        const auto pooled = mne::detail::pool_ubm_event(*tokens);
        if (!pooled) {
            return std::unexpected(analyze_error_of(pooled.error()));
        }
        if (maps) {
            constexpr auto patches = 1600 / UniversalBrainEncoder::tokenSamples;
            const auto width = tokens->shape(2);
            if (feature < 0 || feature >= width || tokens->shape(1) != std::ssize(recording.channelNames) * patches) {
                return std::unexpected(invalid_decode("Encoder output and sensor map dimensions disagree."));
            }
            JSONArray values;
            for (std::int64_t channel = 0; channel < std::ssize(recording.channelNames); ++channel) {
                const auto offset = (channel * patches + 4) * width + feature;
                values.append((static_cast<double>(tokens->data()[offset]) + tokens->data()[offset + width]) * 0.5);
            }
            maps->append(JSONObject{{"sample", sample}, {"values", std::move(values)}});
        }
        JSONArray embedding;
        for (const double value : *pooled) {
            embedding.append(value);
        }
        events.append(JSONObject{{"begin", begin}, {"end", end}, {"sample", sample}, {"condition_id", event["condition_id"]}, {"embedding", std::move(embedding)}});
    }
    return events;
}

CommandOutcome decode_recording(const JSONObject& params)
{
    const auto& training = params["training"];
    const auto& held = params["held_out"];
    const auto begin = original_sample(training["begin"]);
    const auto boundary = original_sample(training["end"]);
    const auto testBegin = original_sample(held["begin"]);
    const auto end = original_sample(held["end"]);
    if (begin < 0 || begin >= boundary || boundary > testBegin || testBegin >= end) {
        return std::unexpected(invalid_decode("Training and held-out intervals must be nonempty and chronological."));
    }
    const auto model = params["model"].to_std_string();
    const auto path = params["raw"].to_std_string();
    if (path.empty() || path.contains('\0') || model.contains('\0') || path_from_utf8(model).extension() != ".onnx") {
        return std::unexpected(invalid_decode("Give a raw recording and a local .onnx encoder."));
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path_from_utf8(model), ec)) {
        return std::unexpected(CommandError{"not_found", "Local UBM encoder not found.", "Set model to an exported .onnx file. No weights are downloaded by this command."});
    }
#ifdef MNE_ANALYZE_HAS_ONNX
    register_onnx_backend();
#endif
    auto encoder = mne::detail::load_ubm_event_encoder(model);
    if (!encoder) {
        return std::unexpected(analyze_error_of(encoder.error(), "Use an Analyze build with ONNX Runtime and an encoder exported by scripts/ml/export_ubm_onnx.py."));
    }
    const bool mapRequested = params.contains("map_feature");
    const auto feature = params["map_feature"].to_int(-1);
    if (mapRequested && (!params["map_feature"].is_integer() || feature < 0 || feature >= encoder->width())) {
        return std::unexpected(invalid_decode(std::format("Choose map_feature from 0 to {} for this encoder.", encoder->width() - 1)));
    }
    const auto modality = encoder->metadata("mne_cpp.device");
    const auto raw = read_raw(path_from_utf8(path));
    if (!raw) {
        return std::unexpected(analyze_error_of(raw.error()));
    }
    const double rate = raw->info.sfreq;
    if (begin < raw->first_samp || end - 1 > raw->last_samp || !std::isfinite(rate) || rate <= 0.0) {
        return std::unexpected(invalid_decode("Intervals must lie on the recording's original sample clock."));
    }
    const UniversalBrainPreprocessor processor(modality == "eeg" ? UniversalBrainDevice::Eeg : UniversalBrainDevice::Meg);
    const auto count = std::ssize(processor.picks(raw->info));
    const auto longest = std::max(boundary - begin, end - testBegin);
    if (!count || count > encoder->channels() || longest > 40000000 / count ||
        static_cast<double>(longest) * 200.0 / rate > static_cast<double>(40000000 / count) ||
        static_cast<double>(std::min(boundary - begin, end - testBegin)) < 8 * rate) {
        return std::unexpected(invalid_decode("Check modality and channel capacity. Each interval needs at least 8 s and at most 40 million channel samples at both recording and encoder rates."));
    }
    auto train = processor.prepareSegment(*raw, begin, boundary);
    if (!train) {
        return std::unexpected(analyze_error_of(train.error()));
    }
    JSONArray sensors;
    if (mapRequested) {
        const auto& locations = train->positions;
        if (locations.frame() != FIFFV_MNE_COORD_MNI_TAL || locations.size() != count) {
            return std::unexpected(invalid_decode("The map requires a position for each sensor in MNI305."));
        }
        for (int i = 0; i < count; ++i) {
            const auto& xyz = locations.rr();
            if (!std::isfinite(xyz(i, 0)) || !std::isfinite(xyz(i, 1)) || !std::isfinite(xyz(i, 2))) {
                return std::unexpected(invalid_decode(std::format("Missing MNI305 position for {}. Check the recording geometry and device-to-head transform.", train->channelNames[i])));
            }
            sensors.append(JSONObject{{"name", train->channelNames[i]}, {"position_m", JSONArray{xyz(i, 0), xyz(i, 1), xyz(i, 2)}}});
        }
    }
    const auto trainRows = encode_events(*encoder, *train, training, rate);
    if (!trainRows) {
        return std::unexpected(trainRows.error());
    }
    auto test = processor.prepareSegment(*raw, testBegin, end, &*train);
    if (!test) {
        return std::unexpected(analyze_error_of(test.error()));
    }
    JSONArray maps;
    const auto heldRows = encode_events(*encoder, *test, held, rate, feature, mapRequested ? &maps : nullptr);
    if (!heldRows) {
        return std::unexpected(heldRows.error());
    }
    JSONArray channels;
    for (int i = 0; i < count; ++i) {
        channels.append(JSONObject{{"name", train->channelNames[i]}, {"median", train->center(i)}, {"iqr_scale", train->scale(i)}});
    }
    const auto features = mne::detail::ubm_event_features(*encoder, channels);
    const auto split = [&](const JSONArray& rows) {
        return JSONObject{{"recording_id", path}, {"features", features}, {"events", rows}};
    };
    auto fit = params;
    fit["training"] = split(*trainRows);
    fit["held_out"] = split(*heldRows);
    auto result = fit_evaluate_export(fit, boundary);
    if (!result) {
        return result;
    }
    auto report = result->to_object();
    report.insert("channels", channels);
    report.insert("sfreq", rate);
    report.insert("first_sample", raw->first_samp);
    report.insert("last_sample", raw->last_samp);
    report.insert("training", training);
    report.insert("held_out", held);
    report.insert("training_embeddings", *trainRows);
    report.insert("held_out_embeddings", *heldRows);
    if (mapRequested) {
        report.insert("sensor_map", JSONObject{{"feature", feature}, {"frame", "MNI305"}, {"sensors", std::move(sensors)}, {"events", std::move(maps)}});
    }
    return report;
}
} // namespace

//=============================================================================================================

CommandEntry mne::analyze_ubm_decode_command()
{
    auto entry = analyze_ubm_probe_command();
    entry.id = "analyze.ubm.decode";
    entry.label = "Decode events from a recording";
    entry.description = "Encodes disjoint 8 s EEG or MEG contexts with a local ONNX encoder, pools the first second after each event, fits on training only and exports the frozen probe. Set map_feature to a zero-based embedding index for held-out sensor maps in MNI305 metres. Original sample clock with exclusive interval ends.";
    const JSONObject sample{{"type", "integer"}, {"minimum", 0}, {"maximum", std::int64_t{2147483648}}};
    const JSONObject condition{{"type", "integer"}, {"minimum", 0}, {"maximum", std::numeric_limits<int>::max()}};
    const auto event = required_object(JSONObject{{"sample", sample}, {"condition_id", condition}});
    const auto interval = required_object(JSONObject{{"begin", sample}, {"end", sample}, {"events", array_schema(event, 1, 256)}});
    const auto properties = entry.params["properties"].to_object();
    const JSONObject text{{"type", "string"}};
    const JSONObject number{{"type", "number"}};
    const auto vectors = properties["training"]["properties"]["events"];
    const JSONObject mapFeature{{"type", "integer"}, {"minimum", 0}, {"maximum", 767}};
    entry.params = analyze_object_schema(JSONObject{{"map_feature", mapFeature}, {"raw", text}, {"model", text}, {"training", interval}, {"held_out", interval}, {"condition_ids", properties["condition_ids"]}, {"shrinkage", properties["shrinkage"]}, {"file", properties["file"]}, {"overwrite", properties["overwrite"]}},
                                         {"raw", "model", "training", "held_out", "condition_ids", "file"});
    auto result = entry.result["properties"].to_object();
    result.insert("channels", array_schema(required_object(JSONObject{{"name", text}, {"median", number}, {"iqr_scale", number}}), 1, 306));
    result.insert("sfreq", number);
    result.insert("first_sample", sample);
    result.insert("last_sample", sample);
    result.insert("training", interval);
    result.insert("held_out", interval);
    result.insert("training_embeddings", vectors);
    result.insert("held_out_embeddings", vectors);
    const auto required = result.keys();
    const auto sensor = required_object(JSONObject{{"name", text}, {"position_m", array_schema(number, 3, 3)}});
    const auto mapEvent = required_object(JSONObject{{"sample", sample}, {"values", array_schema(number, 1, 306)}});
    result.insert("sensor_map", required_object(JSONObject{{"feature", mapFeature}, {"frame", JSONObject{{"type", "string"}, {"enum", JSONArray{"MNI305"}}}}, {"sensors", array_schema(sensor, 1, 306)}, {"events", array_schema(mapEvent, 1, 256)}}));
    entry.result = analyze_object_schema(result, required);
    const auto events = [](std::initializer_list<int> samples) {
        JSONArray rows;
        int index = 0;
        for (int anchor : samples) {
            rows.append(JSONObject{{"sample", anchor}, {"condition_id", 1 + index++ % 4}});
        }
        return rows;
    };
    entry.examples = {JSONObject{{"raw", "MEG/sample/sample_audvis_raw.fif"}, {"model", "universal-brain-xtiny-eeg-fp32.onnx"}, {"file", "audvis-probe.json"}, {"condition_ids", JSONArray{1, 2, 3, 4}}, {"training", JSONObject{{"begin", 25800}, {"end", 90000}, {"events", events({28771, 34532, 39926, 45860, 51881, 57612, 63069, 69063})}}}, {"held_out", JSONObject{{"begin", 108000}, {"end", 150000}, {"events", events({110574, 116527, 121800, 127705})}}}}};
    entry.handler = decode_recording;
    return entry;
}
