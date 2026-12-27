//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     ubm_event_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Private offline UBM event recipe shared by Analyze and Scan.
 */

#ifndef APPS_UBM_EVENT_P_H
#define APPS_UBM_EVENT_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/dsp/dsp.h>
#include <mne/ml/ml.h>
#include <mne/ml/universal_brain_encoder.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace mne::detail
{
/** Bind the pooling recipe to the ordered training medians and IQRs. @since 3.0.0 */
inline std::string ubm_event_recipe(const JSONArray& channels)
{
    return "mne-cpp.ubm-event-mean/1:" + to_hex(SHA256::hash(JSONDocument(channels).to_json(JSONDocument::Compact)));
}

/** Load the fixed eight-second CPU export after backend registration. @since 3.0.0 */
inline Expected<UniversalBrainEncoder> load_ubm_event_encoder(const std::string& model)
{
    const std::array variants{ModelVariant{.file = model, .format = "onnx", .backend = "onnx", .device = InferenceDevice::Cpu, .precision = ModelPrecision::Float32}};
    auto encoder = UniversalBrainEncoder::load(variants, {}, InferencePlacement{.threads = 1, .spinning = false});
    if (!encoder) {
        return encoder;
    }
    const auto modality = encoder->metadata("mne_cpp.device");
    const auto size = encoder->metadata("mne_cpp.size");
    const auto weights = encoder->metadata("mne_cpp.weights");
    const auto licence = encoder->metadata("mne_cpp.weights_licence");
    const auto digest = encoder->metadata("mne_cpp.weights_sha256");
    const auto attribution = encoder->metadata("mne_cpp.attribution");
    const bool released = weights == "release facebook/universal-brain-" + size && licence == "CC-BY-NC-4.0" && digest.size() == 64 && !attribution.empty();
    const bool random = weights.starts_with("random initialisation, seed ") && licence == "none (random initialisation)" && digest.empty();
    if (encoder->metadata("mne_cpp.model") != "universal-brain" || size.empty() || (!released && !random) ||
        (modality != "meg" && modality != "eeg") || encoder->features() != (modality == "meg" ? 8 : 3) || encoder->samples() != 1600 || encoder->width() > 768) {
        return fail(ErrorCode::Format, "Missing or inconsistent UBM encoder metadata or shape.");
    }
    return encoder;
}

/** Derive the feature identity from the loaded encoder, not from a supplied filename. @since 3.0.0 */
inline JSONObject ubm_event_features(const UniversalBrainEncoder& encoder, const JSONArray& channels)
{
    const auto modality = encoder.metadata("mne_cpp.device");
    return JSONObject{{"model_id", "universal-brain-" + encoder.metadata("mne_cpp.size") + "-" + modality},
                      {"mne_cpp.device", modality},
                      {"mne_cpp.weights", encoder.metadata("mne_cpp.weights")},
                      {"mne_cpp.weights_licence", encoder.metadata("mne_cpp.weights_licence")},
                      {"mne_cpp.weights_sha256", encoder.metadata("mne_cpp.weights_sha256")},
                      {"mne_cpp.attribution", encoder.metadata("mne_cpp.attribution")},
                      {"feature_id", ubm_event_recipe(channels)},
                      {"dimensions", encoder.width()}};
}

/** Average [0, 1) s of one event's channel-major tokens after the encoder has removed padding. @since 3.0.0 */
inline Expected<std::vector<double>> pool_ubm_event(const InferenceTensor& tokens)
{
    constexpr auto patches = 1600 / UniversalBrainEncoder::tokenSamples;
    if (tokens.ndim() != 3 || tokens.shape(0) != 1 || tokens.shape(1) <= 0 || tokens.shape(1) % patches != 0 || tokens.shape(2) <= 0 || tokens.shape(2) > 768) {
        return fail(ErrorCode::InvalidArgument, "Expected one eight-second UBM token grid.");
    }
    const auto width = tokens.shape(2);
    const auto channels = tokens.shape(1) / patches;
    std::vector<double> pooled(static_cast<std::size_t>(width));
    for (std::int64_t channel = 0; channel < channels; ++channel) {
        for (const int patch : {4, 5}) {
            const auto offset = (channel * patches + patch) * width;
            for (std::int64_t feature = 0; feature < width; ++feature) {
                pooled[feature] += tokens.data()[offset + feature];
            }
        }
    }
    for (double& value : pooled) {
        if (!std::isfinite(value)) {
            return fail(ErrorCode::InvalidArgument, "Non-finite UBM event embedding.");
        }
        value /= static_cast<double>(2 * channels);
    }
    return pooled;
}

/** Cut [-2, 6) s relative to an event whose onset is in seconds from the prepared segment start. @since 3.0.0 */
inline Expected<std::vector<double>> encode_ubm_event(UniversalBrainEncoder& encoder, const UniversalBrainRecording& recording,
                                                      const InferenceTensor& positions, double onset)
{
    const auto window = recording.windows({onset - 2.0}, 8.0);
    if (!window) {
        return std::unexpected(window.error());
    }
    const auto tokens = encoder.encode(*window, positions);
    if (!tokens) {
        return std::unexpected(tokens.error());
    }
    return pool_ubm_event(*tokens);
}
} // namespace mne::detail

#endif // APPS_UBM_EVENT_P_H
