//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     browse_ubm.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Offline UBM embedding extraction on the original Browse recording clock.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "browse_session.h"
#ifdef MNE_BROWSE_HAS_ONNX
#include "../../common/ubm_event_p.h"
#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/dsp/dsp.h>
#include <mne/ml/backends/onnx/ml_onnx.h>
#include <mne/ml/decoding/universal_brain_probe_p.h>
#include <mne/ml/model_store.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

using namespace mne;

//=============================================================================================================

Expected<JSONObject> BrowseSession::extract_ubm_windows(const JSONObject& params) const
{
#ifndef MNE_BROWSE_HAS_ONNX
    static_cast<void>(params);
    return fail(ErrorCode::Unsupported, "Native extraction needs a Browse build with ONNX Runtime. Use browse.ubm.search for supplied embeddings.");
#else
    const auto& decode = params["decode"];
    const auto sample = [](const JSONValue& value) {
        return value.is_integer() ? value.to_integer() : -1;
    };
    const double rate = sfreq();
    if (!m_raw || decode["recording_id"].to_string() != utf8_from_path(file()) || sample(decode["first_sample"]) != first_sample() ||
        sample(decode["last_sample"]) != last_sample() || decode["sfreq"].to_double() != rate || !std::isfinite(rate) || rate <= 0) {
        return fail(ErrorCode::InvalidArgument, "Analyze recording and original sample clock must match browse.info.");
    }
    const auto training = sample(decode["training"]["begin"]);
    const auto boundary = sample(decode["training_end"]);
    const auto begin = sample(decode["held_out"]["begin"]);
    const auto end = sample(decode["held_out"]["end"]);
    if (training < 0 || training < first_sample() || training >= boundary || boundary != sample(decode["training"]["end"]) || boundary > begin ||
        begin >= end || end - 1 > last_sample() || static_cast<double>(end - begin) < 8 * rate) {
        return fail(ErrorCode::InvalidArgument, "Expected disjoint training and held-out intervals on the original sample clock.");
    }
    const auto& features = decode["features"].to_object();
    const auto& channels = decode["channels"].to_array();
    if (channels.empty() || channels.size() > 306 || !features["dimensions"].is_integer() || features["feature_id"].to_string() != detail::ubm_event_recipe(channels)) {
        return fail(ErrorCode::InvalidArgument, "The ordered training calibration does not match the UBM feature recipe.");
    }
    std::optional<detail::UniversalBrainProbe> probe;
    std::vector<double> scores;
    if (params.contains("probe")) {
        const auto& frozen = params["probe"];
        if (sample(frozen["training_end"]) != boundary || frozen["features"] != decode["features"] ||
            frozen["condition_ids"] != decode["condition_ids"] || frozen["shrinkage"] != decode["shrinkage"]) {
            return fail(ErrorCode::InvalidArgument, "Probe and Analyze report must agree on features, condition order, shrinkage and training end.");
        }
        const detail::UniversalBrainProbe::Features expected{
            features["model_id"].to_std_string(), features["mne_cpp.device"].to_std_string(), features["mne_cpp.weights"].to_std_string(),
            features["mne_cpp.weights_licence"].to_std_string(), features["mne_cpp.weights_sha256"].to_std_string(),
            features["mne_cpp.attribution"].to_std_string(), features["feature_id"].to_std_string(), static_cast<std::size_t>(features["dimensions"].to_int())};
        auto loaded = detail::UniversalBrainProbe::fromJson(JSONDocument(frozen.to_object()).to_json(JSONDocument::Compact), expected);
        if (!loaded) {
            return std::unexpected(loaded.error());
        }
        probe.emplace(std::move(*loaded));
        scores.resize(probe->conditionIds().size());
    }
    UniversalBrainRecording calibration;
    calibration.device = features["mne_cpp.device"].to_string() == "eeg" ? UniversalBrainDevice::Eeg : UniversalBrainDevice::Meg;
    const auto limit = 40000000 / std::ssize(channels);
    if (end - begin > limit || static_cast<double>(end - begin) * calibration.sfreq / rate > static_cast<double>(limit)) {
        return fail(ErrorCode::InvalidArgument, "Held-out interval exceeds 40 million channel samples at the recording or encoder rate.");
    }
    const UniversalBrainPreprocessor processor(calibration.device);
    const auto picks = processor.picks(m_raw->info);
    if (picks.size() != channels.size()) {
        return fail(ErrorCode::InvalidArgument, "Recording channel count differs from the training calibration.");
    }
    calibration.center.resize(std::ssize(channels));
    calibration.scale.resize(std::ssize(channels));
    for (std::size_t i = 0; i < channels.size(); ++i) {
        const auto& row = channels[i];
        const double center = row["median"].to_double();
        const double scale = row["iqr_scale"].to_double();
        const auto name = row["name"].to_std_string();
        if (name.empty() || name != m_raw->info.chs[picks[i]].ch_name || !row["median"].is_number() || !std::isfinite(center) || !std::isfinite(scale) || scale <= 0) {
            return fail(ErrorCode::InvalidArgument, "Check channel name, order, finite median and positive IQR at training row {}.", i);
        }
        calibration.channelNames.push_back(name);
        calibration.center(i) = center;
        calibration.scale(i) = scale;
    }

    // Context bounds round outwards in raw samples. Distinct triggers can still address the same 200 Hz input.
    const auto before = static_cast<std::int64_t>(std::ceil(2 * rate));
    const auto after = static_cast<std::int64_t>(std::ceil(6 * rate));
    const auto& anchors = params["samples"].to_array();
    if (anchors.size() < 2 || anchors.size() > 64) {
        return fail(ErrorCode::InvalidArgument, "Provide 2 to 64 window anchors.");
    }
    std::set<std::int64_t> starts;
    for (const auto& anchor : anchors) {
        const auto at = sample(anchor);
        if (at < begin || at >= end || at - begin < before || end - at < after) {
            return fail(ErrorCode::InvalidArgument, "Expected an integer sample with a complete [-2, 6) s context inside held_out; got {}.", at);
        }
        const double onset = static_cast<double>(at - begin) / rate;
        if (!starts.insert(static_cast<std::int64_t>(std::nearbyint((onset - 2) * calibration.sfreq))).second) {
            return fail(ErrorCode::InvalidArgument, "Repeated 200 Hz encoder window at sample {}.", at);
        }
    }
    // The original reader checks file annotations too. Edits in Browse have recording-relative onsets.
    for (const auto& annotation : annotations()) {
        const auto label = to_lower(annotation.description);
        const auto first = std::nearbyint(annotation.onset * rate);
        const auto stop = std::nearbyint((annotation.onset + annotation.duration) * rate);
        if ((label.starts_with("bad") || label.starts_with("edge")) && first < static_cast<double>(end - first_sample()) &&
            (first >= static_cast<double>(begin - first_sample()) || stop > static_cast<double>(begin - first_sample()))) {
            return fail(ErrorCode::InvalidArgument, "Held-out interval intersects annotation '{}'.", annotation.description);
        }
    }

    const auto model = params["model"].to_std_string();
    std::error_code ec;
    if (model.contains('\0') || path_from_utf8(model).extension() != ".onnx" || !std::filesystem::is_regular_file(path_from_utf8(model), ec)) {
        return fail(ErrorCode::NotFound, "Provide a local .onnx encoder exported by scripts/ml/export_ubm_onnx.py.");
    }
    const auto bytes = std::filesystem::file_size(path_from_utf8(model), ec);
    if (ec || !bytes || bytes > 1024ULL * 1024 * 1024) {
        return fail(ErrorCode::InvalidArgument, "Expected a nonempty standalone ONNX export no larger than 1 GiB.");
    }
    const auto digest = file_sha256(path_from_utf8(model));
    if (!digest || *digest != params["model_sha256"].to_string()) {
        return fail(ErrorCode::InvalidArgument, "Encoder SHA-256 differs from model_sha256. Use sha256 from the trusted ONNX export record, not the weights digest.");
    }
    register_onnx_backend();
    auto encoder = detail::load_ubm_event_encoder(model);
    if (!encoder) {
        return std::unexpected(encoder.error());
    }
    const auto identity = detail::ubm_event_features(*encoder, channels);
    if (encoder->channels() < std::ssize(channels) || identity != features) {
        return fail(ErrorCode::InvalidArgument, "Encoder capacity, shape or provenance differs from Analyze.");
    }
    const auto segment = processor.prepareSegment(*m_raw, begin, end, &calibration);
    if (!segment) {
        return std::unexpected(segment.error());
    }
    const auto positions = segment->channelPositions(1);
    JSONArray windows;
    JSONArray decisions;
    for (const auto& anchor : anchors) {
        const auto at = sample(anchor);
        const auto pooled = detail::encode_ubm_event(*encoder, *segment, positions, static_cast<double>(at - begin) / rate);
        if (!pooled) {
            return std::unexpected(pooled.error());
        }
        if (std::ranges::all_of(*pooled, [](double value) { return value == 0; })) {
            return fail(ErrorCode::InvalidArgument, "Zero embedding at sample {} has no cosine similarity.", at);
        }
        if (probe) {
            const auto predicted = probe->predict(probe->features(), {at, *pooled}, scores);
            if (!predicted) {
                return fail(ErrorCode::InvalidArgument, "Probe cannot score the embedding at sample {}.", at);
            }
            JSONArray odds;
            for (const double score : scores) {
                odds.append(score);
            }
            decisions.append(JSONObject{{"sample", at}, {"predicted", *predicted}, {"scores", std::move(odds)}});
        }
        JSONArray embedding;
        for (const double value : *pooled) {
            embedding.append(value);
        }
        windows.append(JSONObject{{"begin", at - before}, {"sample", at}, {"end", at + after}, {"embedding", std::move(embedding)}});
        if (m_epochListener) {
            m_epochListener();
        }
    }
    JSONObject result{{"file", utf8_from_path(file())}, {"first_sample", first_sample()}, {"last_sample", last_sample()}, {"sfreq", rate}, {"features", identity}, {"model_sha256", *digest}, {"windows", std::move(windows)}};
    if (probe) {
        // Preserve request order in windows, but the annotation command requires chronological decisions.
        std::ranges::sort(decisions, {}, [](const JSONValue& row) { return row["sample"].to_integer(); });
        result.insert("predictions", JSONObject{{"recording_id", decode["recording_id"]}, {"first_sample", first_sample()}, {"last_sample", last_sample()}, {"sfreq", rate}, {"features", identity}, {"condition_ids", params["probe"]["condition_ids"]}, {"decisions", std::move(decisions)}});
    }
    return result;
#endif
}
