//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Encode EEG or MEG with the Universal Brain Model in ONNX Runtime, and measure its latency
 *
 * Lists the Universal Brain Model in the model store (its manifest, the licence, what is installed), then encodes
 * two 8-s windows of the MNE sample data (2 s before the first left tone after 20 s and the first right checkerboard
 * after 120 s) with an exported encoder: UniversalBrainPreprocessor prepares the inputs, UniversalBrainEncoder runs
 * the model through ONNX Runtime on the CPU or the device given with --device. The encoder comes from --model (an ONNX file made by
 * scripts/ml/export_ubm_onnx.py) or from the store (--store-model, after a person installed it); without either the
 * example says how to make one and stops. No weights are downloaded, and an agent cannot accept the licence of the
 * weights for a person. With MNE_CPP_FIGURE_DIR set, what each 0.5-s token of the first window reads is saved there as
 * a figure. With --runs it is the benchmark harness of the
 * encoder: latency of single windows (DurationHistogram: p50, p99, p99.9) and the peak memory of the process, on
 * inputs of the model's shape, written as JSON with --json.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/dsp/dsp.h>
#include <mne/io/io.h>
#include <mne/ml/backends/onnx/ml_onnx.h>
#include <mne/ml/ml.h>
#include <mne/ml/model_store.h>
#include <mne/ml/universal_brain_encoder.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <optional>
#include <print>
#include <random>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using Eigen::Index;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr double kWindow = 8.0; // s, the window of pretraining

double mib(std::uint64_t bytes)
{
    return static_cast<double>(bytes) / (1024.0 * 1024.0);
}

double ms(std::chrono::nanoseconds duration)
{
    return std::chrono::duration<double, std::milli>(duration).count();
}

/** @return The mean token of each window of @p tokens (windows, tokens, width), as columns. */
Eigen::MatrixXd mean_tokens(const InferenceTensor& tokens)
{
    const Index windows = tokens.shape(0);
    const Index count = tokens.shape(1);
    const Index width = tokens.shape(2);
    Eigen::MatrixXd means(width, windows);
    for (Index w = 0; w < windows; ++w) {
        const Eigen::Map<const Eigen::MatrixXf> window(tokens.data() + w * count * width, width, count);
        means.col(w) = window.cast<double>().rowwise().mean();
    }
    return means;
}

/** @return The time of the first event @p id after @p after s, in s from the first sample; @p fallback without one. */
double event_after(const Raw& raw, int id, double after, double fallback)
{
    auto events = Events::find_events(raw);
    if (!events) {
        return fallback;
    }
    const double sfreq = static_cast<double>(raw.info.sfreq);
    for (Index e = 0; e < events->events.rows(); ++e) {
        const double t = static_cast<double>(events->events(e, 0) - raw.first_samp) / sfreq;
        if (events->events(e, 2) == id && t > after) {
            return t;
        }
    }
    return fallback;
}

/** Writes @p values (channels x tokens of one window) as an image, a row per channel and a column per 0.5-s token. */
void write_token_figure(const Eigen::MatrixXd& values, const std::string& name, const std::string& title, const std::string& unit,
                        const std::string& caption)
{
    const Eigen::MatrixXd rowMajor = values.transpose(); // Eigen stores columns; ImagePlot reads rows
    ImagePlot plot;
    plot.set_data(static_cast<int>(values.rows()), static_cast<int>(values.cols()), std::vector<double>(rowMajor.data(), rowMajor.data() + rowMajor.size()));
    plot.set_extent(0.25, 0.5 * static_cast<double>(values.cols()) - 0.25, static_cast<double>(values.rows()), 1.0);
    plot.set_colormap("viridis");
    plot.set_title(title);
    plot.set_x_label("token centre in the window (s)");
    plot.set_y_label("channel (order of the recording)");
    plot.set_colorbar_label(unit);
    const FontTextMetrics metrics(FontLibrary::shared());
    FigureWriter::save(plot.render(760, 760, metrics, Font{"", 0.0, 13.0}), name, caption);
}

/** @return The RMS of each token of window @p w of @p x (windows, channels, samples): channels x tokens. */
Eigen::MatrixXd token_rms(const InferenceTensor& x, Index w, Index tokenSamples)
{
    const Index channels = x.shape(1);
    const Index samples = x.shape(2);
    Eigen::MatrixXd rms(channels, samples / tokenSamples);
    for (Index c = 0; c < channels; ++c) {
        const float* row = x.data() + (w * channels + c) * samples;
        for (Index t = 0; t < rms.cols(); ++t) {
            const Eigen::Map<const Eigen::VectorXf> token(row + t * tokenSamples, tokenSamples);
            rms(c, t) = std::sqrt(token.cast<double>().squaredNorm() / static_cast<double>(tokenSamples));
        }
    }
    return rms;
}

/** Lists the models of @p manifest with what @p store holds of them. */
void list_store(const ModelManifest& manifest, const ModelStore& store)
{
    std::println("{} {} by {}: files under {}{}",
                 manifest.title,
                 manifest.version,
                 manifest.publisher,
                 manifest.licence.id,
                 manifest.licence.non_commercial ? " (non-commercial use only)" : "");
    std::println("Store {}: {:.1f} MiB in use", utf8_from_path(store.root()), mib(store.diskUsage()));
    for (const ManifestModel& model : manifest.models) {
        const std::optional<InstalledModel> installed = store.find(model.id);
        const ManifestVariant& variant = model.variants.front();
        std::println("  {:<28} {:>11} parameters  {:<17}  {:<13}  licence {}",
                     model.id,
                     model.parameters,
                     variant.published ? "published" : "not yet published",
                     installed && !installed->files.empty() ? "installed" : "not installed",
                     store.licenceAccepted(manifest, model.id) ? "accepted" : "not accepted");
    }
}

/** Measures single-window latency over @p runs runs after @p warmup runs; @return the summary as JSON, empty on failure. */
JSONObject benchmark(UniversalBrainEncoder& encoder, int warmup, int runs, double loadSeconds, std::uint64_t peakBeforeLoad)
{
    // Inputs of the model's shape: every channel used, clipped noise at positions on a 9-cm sphere
    std::mt19937 generator(2026);
    std::normal_distribution<float> noise(0.0f, 3.0f);
    const std::int64_t channels = encoder.channels();
    const std::int64_t features = encoder.features();
    std::vector<float> x(static_cast<std::size_t>(channels * encoder.samples()));
    for (float& value : x) {
        value = std::clamp(noise(generator), -20.0f, 20.0f);
    }
    std::vector<float> positions(static_cast<std::size_t>(channels * features), 0.0f);
    for (std::int64_t c = 0; c < channels; ++c) {
        Eigen::Vector3f direction(noise(generator), noise(generator), noise(generator));
        direction.normalize();
        for (int k = 0; k < 3; ++k) {
            positions[static_cast<std::size_t>(c * features + k)] = 0.09f * direction(k);
        }
        if (features == 8) {
            positions[static_cast<std::size_t>(c * features + (c % 3 == 0 ? 6 : 7))] = 1.0f;
        }
    }
    auto first = encoder.encode(InferenceTensor(std::move(x), {1, channels, encoder.samples()}), InferenceTensor(std::move(positions), {1, channels, features}));
    if (!first) {
        Log::critical("{}", first.error().what());
        return {};
    }

    //! [duration_histogram_benchmark]
    DurationHistogram latency;
    for (int r = 0; r < warmup + runs; ++r) {
        const auto start = std::chrono::steady_clock::now();
        if (!encoder.run()) {
            Log::critical("the encoder failed in run {}", r);
            return {};
        }
        if (r >= warmup) {
            latency.record(std::chrono::steady_clock::now() - start);
        }
    }
    const DurationSummary summary = latency.summary();
    //! [duration_histogram_benchmark]
    const std::uint64_t peak = peak_memory_bytes();
    std::println("{} runs after {} warm-up runs on {} with {}: p50 {:.2f} ms, p99 {:.2f} ms, p99.9 {:.2f} ms, max {:.2f} ms, mean {:.2f} ms",
                 summary.count,
                 warmup,
                 inference_device_name(encoder.choice().device),
                 encoder.choice().backend,
                 ms(summary.p50),
                 ms(summary.p99),
                 ms(summary.p999),
                 ms(summary.max),
                 ms(summary.mean));
    std::println("Load {:.2f} s; peak memory {:.1f} MiB ({:.1f} MiB before the model was loaded)", loadSeconds, mib(peak), mib(peakBeforeLoad));
    return JSONObject{{"runs", static_cast<std::int64_t>(summary.count)},
                      {"warmup", warmup},
                      {"device", std::string(inference_device_name(encoder.choice().device))},
                      {"backend", encoder.choice().backend},
                      {"p50_ms", ms(summary.p50)},
                      {"p99_ms", ms(summary.p99)},
                      {"p999_ms", ms(summary.p999)},
                      {"max_ms", ms(summary.max)},
                      {"mean_ms", ms(summary.mean)},
                      {"min_ms", ms(summary.min)},
                      {"load_s", loadSeconds},
                      {"peak_memory_mib", mib(peak)},
                      {"peak_memory_before_load_mib", mib(peakBeforeLoad)},
                      {"channels", channels},
                      {"samples", encoder.samples()},
                      {"width", encoder.width()},
                      {"size", encoder.metadata("mne_cpp.size")},
                      {"modality", encoder.metadata("mne_cpp.device")},
                      {"weights", encoder.metadata("mne_cpp.weights")}};
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    const std::string appDir = utf8_from_path(executable_dir());
    CommandLineParser parser("Encode EEG or MEG with the Universal Brain Model in ONNX Runtime, and measure its latency.");
    parser.add_help_option();
    parser.add_option({{"raw"}, "Raw recording.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif"});
    parser.add_option({{"manifest"}, "Manifest of the Universal Brain Model.", "file", appDir + "/../resources/models/universal-brain.json"});
    parser.add_option({{"modality"}, "eeg or meg.", "name", "meg"});
    parser.add_option({{"model"}, "An exported encoder (ONNX) of the modality; see scripts/ml/export_ubm_onnx.py.", "file", ""});
    parser.add_option({{"store-model"}, "An installed model of the store, e.g. universal-brain-small-meg.", "id", ""});
    parser.add_option({{"device"}, "Preferred device: cpu or coreml (falls back to the CPU).", "name", "cpu"});
    parser.add_option({{"threads"}, "Operator threads.", "count", "1"});
    parser.add_option({{"runs"}, "Benchmark: timed runs of single windows (0: encode the sample data).", "count", "0"});
    parser.add_option({{"warmup"}, "Benchmark: untimed runs first.", "count", "10"});
    parser.add_option({{"json"}, "Benchmark: write the results here.", "file", ""});
    parser.process(argc, argv, "ex_ubm_encoder", MNE_CPP_VERSION);

    //! [model_store_usage]
    auto manifest = ModelManifest::read(path_from_utf8(parser.value("manifest")));
    if (!manifest) {
        Log::critical("{}", manifest.error().what());
        return 1;
    }
    ModelStore store; // user_settings_dir()/models; it installs a file only after a person accepted its licence
    list_store(*manifest, store);
    {
        // Code that runs for an agent, a script or the control channel can never accept a licence for a person (D53)
        const UnattendedScope agent;
        const std::string& id = manifest->models.front().id;
        auto refused = store.acceptLicence(*manifest, id, HumanConsent::fromDialog(id, manifest->licence.id));
        std::println("An agent accepting the licence of {}: {}", id, refused ? "accepted" : refused.error().what());
    }
    //! [model_store_usage]

    const std::string modality = parser.value("modality");
    const std::optional<InferenceDevice> device = inference_device_from_name(parser.value("device"));
    if ((modality != "eeg" && modality != "meg") || !device) {
        Log::critical("--modality is eeg or meg, --device a device name such as cpu or coreml");
        return 1;
    }
    std::vector<ModelVariant> variants;
    if (!parser.value("model").empty()) {
        variants.push_back(ModelVariant{.file = parser.value("model"), .format = "onnx", .backend = "", .device = *device, .precision = ModelPrecision::Float32});
    } else if (!parser.value("store-model").empty()) {
        auto installed = store.resolve(parser.value("store-model")); // offline; the files' SHA-256 checked again
        if (!installed) {
            Log::critical("{}", installed.error().what());
            return 1;
        }
        variants = std::move(*installed);
    }

    const int threads = std::max(1, std::stoi(parser.value("threads")));
    const int runs = std::max(0, std::stoi(parser.value("runs")));
    if (runs > 0 && variants.empty()) {
        Log::critical("--runs needs an encoder: --model or --store-model");
        return 1;
    }

    // The inputs: two windows of the sample data, and what each 0.5-s token of the first one reads
    std::optional<UniversalBrainRecording> recording;
    std::optional<InferenceTensor> x;
    std::vector<double> starts;
    if (runs == 0) {
        auto raw = read_raw(path_from_utf8(parser.value("raw")));
        if (!raw) {
            Log::critical("{}", raw.error().what());
            return 1;
        }
        Eigen::MatrixXd data;
        Eigen::MatrixXd times;
        if (!raw->read_raw_segment(data, times)) {
            Log::critical("Cannot read the data of {}", parser.value("raw"));
            return 1;
        }
        starts = {event_after(*raw, 1, 20.0, 22.0) - 2.0, event_after(*raw, 4, 120.0, 122.0) - 2.0};
        const UniversalBrainPreprocessor preprocessor(modality == "eeg" ? UniversalBrainDevice::Eeg : UniversalBrainDevice::Meg);
        auto prepared = preprocessor.prepare(raw->info, data);
        if (!prepared) {
            Log::critical("{}", prepared.error().what());
            return 1;
        }
        auto windows = prepared->windows(starts, kWindow);
        if (!windows) {
            Log::critical("{}", windows.error().what());
            return 1;
        }
        recording = std::move(*prepared);
        x = std::move(*windows);
        write_token_figure(token_rms(*x, 0, UniversalBrainRecording::tokenSamples),
                           "ubm_token_inputs",
                           std::format("What the 16 tokens of each {} channel read: 8 s from {:.2f} s", modality == "eeg" ? "EEG" : "MEG", starts[0]),
                           "RMS of the token's 100 samples (robust-scaled)",
                           std::format("The input of the Universal Brain Model encoder for one 8-s window of the MNE sample data ({} {} channels, from "
                                       "{:.2f} s; the left tone at 2 s into the window, in the fifth token): each channel is cut into 16 tokens of "
                                       "0.5 s (100 samples at 200 Hz), and the encoder turns each into one vector. Colour: RMS of the token's "
                                       "robust-scaled samples.",
                                       recording->channelNames.size(),
                                       modality == "eeg" ? "EEG" : "MEG",
                                       starts[0]));
    }
    if (variants.empty()) {
        std::println("No encoder given. Make one with random weights (no licence involved):\n"
                     "  python scripts/ml/export_ubm_onnx.py --sizes xtiny --devices {} --out <folder>\n"
                     "and pass --model <folder>/universal-brain-xtiny-{}-fp32-seed33.onnx.",
                     modality,
                     modality);
        return 0;
    }

    const std::uint64_t peakBeforeLoad = peak_memory_bytes();
    register_onnx_backend();
    VariantPreferences preferences;
    preferences.devices = {*device, InferenceDevice::Cpu};
    const auto loadStart = std::chrono::steady_clock::now();
    //! [universal_brain_encoder_usage]
    auto encoder = UniversalBrainEncoder::load(variants, preferences, InferencePlacement{.threads = threads, .spinning = false});
    //! [universal_brain_encoder_usage]
    const double loadSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - loadStart).count();
    if (!encoder) {
        Log::critical("{}", encoder.error().what());
        return 1;
    }
    std::println("Encoder {} on {}: {} channels x {} samples -> {} tokens of width {} per channel; weights: {}; licence of the weights: {}",
                 encoder->metadata("mne_cpp.size"),
                 inference_device_name(encoder->choice().device),
                 encoder->channels(),
                 encoder->samples(),
                 encoder->tokensPerChannel(),
                 encoder->width(),
                 encoder->metadata("mne_cpp.weights"),
                 encoder->metadata("mne_cpp.weights_licence"));
    std::println("Choice: {}", encoder->choice().reason);

    if (runs > 0) {
        const JSONObject result = benchmark(*encoder, std::max(0, std::stoi(parser.value("warmup"))), runs, loadSeconds, peakBeforeLoad);
        if (result.empty()) {
            return 1;
        }
        if (!parser.value("json").empty()) {
            if (auto written = write_text_file(path_from_utf8(parser.value("json")), JSONDocument(result).to_json()); !written) {
                Log::critical("{}", written.error().what());
                return 1;
            }
        }
        return 0;
    }

    auto tokens = encoder->encode(*x, recording->channelPositions(static_cast<Index>(starts.size())));
    if (!tokens) {
        Log::critical("{}", tokens.error().what());
        return 1;
    }
    const Eigen::MatrixXd means = mean_tokens(*tokens);
    std::println("{}: {} channels, windows from {:.2f} s and {:.2f} s -> tokens {}x{}x{}",
                 modality,
                 recording->channelNames.size(),
                 starts[0],
                 starts[1],
                 tokens->shape(0),
                 tokens->shape(1),
                 tokens->shape(2));
    std::println("Mean token norms {:.4f} and {:.4f}; cosine of the two windows' mean tokens {:.6f}",
                 means.col(0).norm(),
                 means.col(1).norm(),
                 means.col(0).dot(means.col(1)) / (means.col(0).norm() * means.col(1).norm()));
    // Where the tokens land: token c * 16 + t is channel c in the t-th 0.5 s
    const Index tokensPerChannel = encoder->tokensPerChannel();
    Eigen::MatrixXd norms(static_cast<Index>(recording->channelNames.size()), tokensPerChannel);
    for (Index c = 0; c < norms.rows(); ++c) {
        for (Index t = 0; t < tokensPerChannel; ++t) {
            const Eigen::Map<const Eigen::VectorXf> token(tokens->data() + (c * tokensPerChannel + t) * tokens->shape(2), tokens->shape(2));
            norms(c, t) = token.cast<double>().norm();
        }
    }
    // The encoder ends with an RMS norm, whose weights are 1 in the random initialisation: every token's norm is then
    // the square root of its width
    std::println("Token norms {:.6f} to {:.6f} (square root of the width {:.6f})",
                 norms.minCoeff(),
                 norms.maxCoeff(),
                 std::sqrt(static_cast<double>(tokens->shape(2))));
    std::println("Token of {} in its first 0.5 s (first 4 of {} values): {:.4f} {:.4f} {:.4f} {:.4f}",
                 recording->channelNames.front(),
                 tokens->shape(2),
                 tokens->data()[0],
                 tokens->data()[1],
                 tokens->data()[2],
                 tokens->data()[3]);
    return 0;
}
