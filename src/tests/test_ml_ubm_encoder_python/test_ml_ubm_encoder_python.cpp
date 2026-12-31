//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_ml_ubm_encoder_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The Universal Brain Model encoder in ONNX Runtime (UniversalBrainEncoder) against PyTorch on the MNE sample
 *           data, for every size and both devices.
 *
 * The expected values were generated with PyTorch and universal_brain (the reference encoders of universal_brain
 * 0.1.1 / neuraltrain 0.5.0 in PyTorch 2.15 on the inputs of universal_brain.load_processor, NeuralSet 0.5 with
 * MNE-Python 1.13; data/make_ubm_encoder_oracle.py), with neuraltrain's deterministic random initialisation (seed 33)
 * instead of the released weights, whose licence nobody accepted (D53): the conversion and the runtime path are the
 * same. The generator writes the ONNX files, the inputs and the PyTorch tokens into a cache (MNE_CPP_UBM_PARITY_DIR,
 * default <build>/ubm_parity; hundreds of MB, never committed). Only an absent default cache skips the test.
 * The committed data/ubm_encoder_oracle.json holds the SHA-256 of every ONNX file, the sums of the
 * inputs and tokens and an excerpt, so the cache is checked to be the one of the oracle.
 *
 * The separate --windows-cpu check also requires the Windows CPU export and compares to its independently
 * generated PyTorch excerpts. It retains the common input, shape, token sum and numerical checks. It is
 * supplemental evidence and does not qualify a cache against the original cross-platform reference.
 *
 * Two comparisons per size and device, on the four 8-s windows of the preprocessing oracle:
 *
 * - same inputs: ONNX Runtime (CPU) on the reference inputs against PyTorch. Tolerance 2e-5 absolute and a cosine
 *   of 0.99999 per token: float32 with another order of summation (the reference packs the valid tokens of a batch
 *   into one sequence, the export attends within the window with a key mask); measured 1.7e-6 to 2.9e-6.
 * - C++ inputs: UniversalBrainPreprocessor on the same recording through UniversalBrainEncoder against PyTorch.
 *   Tolerance 1e-4 absolute and 0.99999 cosine; measured 8.8e-6 to 2.3e-5. The signals are equal (0 for EEG, 1e-13
 *   for MEG), the positions differ by float32 rounding (7e-9 m EEG, 1.2e-7 m MEG), which the position embedding
 *   (frequencies up to 32 at coordinate scale 5) amplifies about 150-fold.
 * - Core ML (opt-in, MNE_CPP_UBM_PARITY_COREML="all" or a list of <size>-<device>): the same file on the Core ML
 *   execution provider, same inputs. Tolerance 1e-3 absolute and 0.99999 cosine; measured 3.4e-4 to 4.0e-4 (EEG all
 *   sizes, MEG xtiny and tiny), a scale of about 1e-4 per token while the direction stays (1 - cosine < 5e-10).
 *
 * Where they land: tokens are compared index by index, channel-major (channel c, 0.5-s step t at c * 16 + t), so a
 * token of another channel or time would fail.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/json.h>
#include <mne/base/sha256.h>
#include <mne/base/string_utils.h>
#include <mne/core/info.h>
#include <mne/core/raw.h>
#include <mne/dsp/universal_brain_preprocessor.h>
#include <mne/io/raw_reader.h>
#include <mne/ml/backend_description.h>
#include <mne/ml/bound_inference.h>
#include <mne/ml/backends/onnx/onnx_backend.h>
#include <mne/ml/inference_backend_registry.h>
#include <mne/ml/inference_tensor.h>
#include <mne/ml/model_variant.h>
#include <mne/ml/universal_brain_encoder.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

int g_failures = 0; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): counted by CHECK

#define CHECK(condition)                                                                       \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (false)

constexpr double same_input_abs_tolerance = 2e-5;
constexpr double cpp_input_abs_tolerance = 1e-4;
constexpr double cosine_tolerance = 0.99999;
constexpr double sum_tolerance = 1e-6;
constexpr double excerpt_tolerance = 1e-6;
constexpr int encoder_threads = 2;
constexpr double coreml_abs_tolerance = 1e-3;
constexpr double coreml_cosine_tolerance = 0.99999;

/**
 * @return Whether to compare @p size and @p device on Core ML: the ONNX Runtime of the process offers it and
 *         MNE_CPP_UBM_PARITY_COREML lists "<size>-<device>" (comma-separated) or says "all". Opt-in, since Core ML takes up to a minute
 *         per window and runs out of memory for MEG small and base on a 16-GB machine.
 */
bool coreml_requested(const std::string& size, const std::string& device)
{
    const char* list = std::getenv("MNE_CPP_UBM_PARITY_COREML");
    if (list == nullptr || *list == '\0') {
        return false;
    }
    const StringList requested = split(list, ',');
    const std::optional<BackendDescription> onnx = InferenceBackendRegistry::instance().description("onnx");
    return onnx && onnx->is_available(InferenceDevice::CoreMl) && std::ranges::any_of(requested, [&](const std::string& item) { return item == "all" || item == size + "-" + device; });
}

JSONDocument read_json(const std::filesystem::path& path)
{
    std::ifstream in(path);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return JSONDocument::from_json(text);
}

std::vector<std::int64_t> shape_of(const JSONValue& values)
{
    std::vector<std::int64_t> shape;
    for (const JSONValue& value : values.to_array(JSONArray())) {
        shape.push_back(value.to_integer());
    }
    return shape;
}

/** Size allocations from the native input or pinned oracle, never from an unchecked cache manifest. */
std::optional<InferenceTensor> read_tensor(const std::filesystem::path& dir, const JSONValue& entry,
                                           const std::vector<std::int64_t>& expected)
{
    const std::string file(entry["file"].to_string());
    const auto name = path_from_utf8(file);
    if (file.empty() || name != name.filename() || expected.size() != 3 || shape_of(entry["shape"]) != expected) {
        std::fprintf(stderr, "Invalid UBM cache filename or tensor shape for '%s'\n", file.c_str());
        return std::nullopt;
    }
    std::size_t bytes = sizeof(float);
    for (const auto dimension : expected) {
        if (dimension <= 0 || static_cast<std::uint64_t>(dimension) > std::numeric_limits<std::size_t>::max() / bytes) {
            return std::nullopt;
        }
        bytes *= static_cast<std::size_t>(dimension);
    }
    std::error_code error;
    if (std::filesystem::file_size(dir / name, error) != bytes || error) {
        std::fprintf(stderr, "Missing or incomplete UBM tensor %s (expected %zu bytes)\n", file.c_str(), bytes);
        return std::nullopt;
    }
    std::vector<float> values(bytes / sizeof(float));
    std::ifstream in(dir / name, std::ios::binary);
    if (!in.read(reinterpret_cast<char*>(values.data()), static_cast<std::streamsize>(bytes)) ||
        !std::ranges::all_of(values, [](float value) { return std::isfinite(value); })) {
        std::fprintf(stderr, "Unreadable or non-finite UBM tensor %s\n", file.c_str());
        return std::nullopt;
    }
    return InferenceTensor(std::move(values), expected);
}

std::string file_sha256(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return "missing or unreadable file";
    }
    SHA256 hash;
    std::vector<char> block(std::size_t{1} << 20);
    while (in.read(block.data(), static_cast<std::streamsize>(block.size())) || in.gcount() > 0) {
        hash.update(std::as_bytes(std::span(block.data(), static_cast<std::size_t>(in.gcount()))));
    }
    if (!in.eof()) {
        return "read error";
    }
    const SHA256::Digest digest = hash.digest();
    return to_hex(digest);
}

/** @return Whether the sum and sum of squares of each window of @p tensor equal @p want within sum_tolerance (relative). */
bool sums_match(const InferenceTensor& tensor, const JSONValue& want)
{
    const std::int64_t windows = tensor.shape(0);
    const std::int64_t perWindow = tensor.size() / std::max<std::int64_t>(windows, 1);
    const JSONArray sums = want["sum"].to_array(JSONArray());
    const JSONArray squares = want["sum_squares"].to_array(JSONArray());
    if (static_cast<std::int64_t>(sums.size()) != windows || static_cast<std::int64_t>(squares.size()) != windows) {
        return false;
    }
    for (std::int64_t w = 0; w < windows; ++w) {
        const Eigen::Map<const Eigen::VectorXf> values(tensor.data() + w * perWindow, perWindow);
        const double scale = std::sqrt(static_cast<double>(perWindow) * squares.at(static_cast<std::size_t>(w)).to_double());
        if (std::abs(values.cast<double>().sum() - sums.at(static_cast<std::size_t>(w)).to_double()) > sum_tolerance * std::max(scale, 1.0) || std::abs(values.cast<double>().squaredNorm() - squares.at(static_cast<std::size_t>(w)).to_double()) > sum_tolerance * squares.at(static_cast<std::size_t>(w)).to_double()) {
            return false;
        }
    }
    return true;
}

/** Largest absolute and relative difference and smallest cosine of two token tensors of the same shape. */
struct Difference
{
    double maxAbs = 1e300;
    double maxRel = 1e300;
    double minCosine = -1.0;
};

Difference difference(const InferenceTensor& got, const InferenceTensor& want)
{
    Difference result;
    if (got.shape() != want.shape() || got.ndim() != 3 || got.size() == 0) {
        return result;
    }
    const std::int64_t width = want.shape(2);
    const std::int64_t tokens = want.size() / width;
    const Eigen::Map<const Eigen::MatrixXf> a(got.data(), width, tokens);
    const Eigen::Map<const Eigen::MatrixXf> b(want.data(), width, tokens);
    if (!a.allFinite() || !b.allFinite()) {
        return result;
    }
    const Eigen::MatrixXd ad = a.cast<double>();
    const Eigen::MatrixXd bd = b.cast<double>();
    result.maxAbs = (ad - bd).cwiseAbs().maxCoeff();
    result.maxRel = result.maxAbs / std::max(bd.cwiseAbs().maxCoeff(), 1e-300);
    const Eigen::RowVectorXd dots = ad.cwiseProduct(bd).colwise().sum();
    const Eigen::RowVectorXd norms = ad.colwise().norm().cwiseProduct(bd.colwise().norm());
    result.minCosine = dots.cwiseQuotient(norms.cwiseMax(1e-300)).minCoeff();
    return result;
}

double max_abs_difference(const InferenceTensor& got, const InferenceTensor& want)
{
    if (got.shape() != want.shape()) {
        return 1e300;
    }
    const Eigen::Map<const Eigen::VectorXf> a(got.data(), got.size());
    const Eigen::Map<const Eigen::VectorXf> b(want.data(), want.size());
    return a.allFinite() && b.allFinite() ? (a - b).cwiseAbs().maxCoeff() : 1e300;
}

void compare_device(const std::string& device,
                    UniversalBrainDevice which,
                    const JSONDocument& oracle,
                    const JSONDocument& exportReference,
                    const JSONDocument& cache,
                    const std::filesystem::path& dir,
                    const Raw& raw,
                    const Eigen::MatrixXd& all)
{
    const JSONValue& want = oracle["devices"][device];
    const JSONValue& files = cache["devices"][device];
    std::vector<double> starts;
    for (const JSONValue& start : oracle["starts"].to_array(JSONArray())) {
        starts.push_back(start.to_double());
    }

    if (!want.is_object() || !files.is_object() || files["channels"] != want["channels"] || files["capacity"] != want["capacity"]) {
        std::fprintf(stderr, "%s: missing device or incorrect channel count or capacity in the UBM cache\n", device.c_str());
        ++g_failures;
        return;
    }

    // The C++ inputs of the same recording
    const UniversalBrainPreprocessor preprocessor(which);
    auto recording = preprocessor.prepare(raw.info, all);
    CHECK(recording.has_value());
    if (!recording) {
        return;
    }
    auto x = recording->windows(starts);
    CHECK(x.has_value());
    if (!x) {
        return;
    }
    const InferenceTensor positions = recording->channelPositions(static_cast<Eigen::Index>(starts.size()));
    const auto signals = read_tensor(dir, files["x"], x->shape());
    const auto coordinates = read_tensor(dir, files["channel_positions"], positions.shape());
    if (!signals || !coordinates) {
        ++g_failures;
        return;
    }
    const auto& refX = *signals;
    const auto& refPositions = *coordinates;
    CHECK(sums_match(refX, want["x"]));
    CHECK(sums_match(refPositions, want["channel_positions"]));
    const double inputError = max_abs_difference(*x, refX);
    const double positionError = max_abs_difference(positions, refPositions);
    CHECK(inputError < 2e-6);
    CHECK(positionError < 1e-6);
    std::printf("%s: %lld channels, C++ inputs vs reference max abs %.2e (x), %.2e (positions)\n",
                device.c_str(),
                static_cast<long long>(x->shape(1)),
                inputError,
                positionError);

    for (const char* name : {"xtiny", "tiny", "small", "base"}) {
        const std::string size(name);
        const JSONValue& wantSize = want["sizes"][size];
        const JSONValue& fileSize = files["sizes"][size];
        const JSONValue& exported = exportReference["devices"][device]["sizes"][size];
        if (exported["model"] != wantSize["model"] || exported["parameters"] != wantSize["parameters"] ||
            exported["tokens_shape"] != wantSize["tokens_shape"] || !exported["excerpt"].is_array()) {
            std::fprintf(stderr, "%s %s: incompatible encoder reference\n", device.c_str(), name);
            ++g_failures;
            continue;
        }
        if (!wantSize.is_object() || !fileSize.is_object() || fileSize["model"] != wantSize["model"]) {
            std::fprintf(stderr, "%s %s: missing or incorrect model entry. Generate the complete cache without --sizes.\n", device.c_str(), name);
            ++g_failures;
            continue;
        }
        const auto model = dir / path_from_utf8(wantSize["model"].to_string());
        const int before = g_failures;
        const auto actualHash = file_sha256(model);
        const std::string pinnedHash(exported["model_sha256"].to_string());
        if (actualHash != pinnedHash) {
            std::fprintf(stderr, "%s %s: model SHA-256 mismatch (expected %s, got %s)\n", device.c_str(), name,
                         pinnedHash.c_str(), actualHash.c_str());
            ++g_failures;
        }
        const auto tokens = read_tensor(dir, fileSize["tokens"], shape_of(wantSize["tokens_shape"]));
        if (!tokens) {
            ++g_failures;
            continue;
        }
        const auto& refTokens = *tokens;
        if (!sums_match(refTokens, wantSize["tokens"])) {
            std::fprintf(stderr, "%s %s: PyTorch token sums differ from the pinned reference\n", device.c_str(), name);
            ++g_failures;
        }
        // The excerpt: windows x tokens 0, 1, 15, 16 x the first dimensions
        const JSONArray excerpt = exported["excerpt"].to_array(JSONArray());
        const JSONArray excerptTokens = oracle["excerpt_tokens"].to_array(JSONArray());
        if (excerpt.size() != starts.size() || excerptTokens.empty()) {
            ++g_failures;
            continue;
        }
        double excerptError = 0.0;
        for (std::size_t w = 0; w < excerpt.size(); ++w) {
            if (excerpt.at(w).to_array().size() != excerptTokens.size()) {
                ++g_failures;
                continue;
            }
            for (std::size_t t = 0; t < excerptTokens.size(); ++t) {
                const JSONArray values = excerpt.at(w).to_array(JSONArray()).at(t).to_array(JSONArray());
                const std::int64_t token = excerptTokens.at(t).to_integer();
                if (token < 0 || token >= refTokens.shape(1) || values.empty() ||
                    std::ssize(values) != oracle["excerpt_dims"].to_integer() || std::ssize(values) > refTokens.shape(2)) {
                    ++g_failures;
                    continue;
                }
                for (std::size_t d = 0; d < values.size(); ++d) {
                    if (!values.at(d).is_number()) {
                        ++g_failures;
                        continue;
                    }
                    const float got = refTokens.data()[(static_cast<std::int64_t>(w) * refTokens.shape(1) + token) * refTokens.shape(2) + static_cast<std::int64_t>(d)];
                    excerptError = std::max(excerptError, std::abs(static_cast<double>(got) - values.at(d).to_double()));
                }
            }
        }
        if (!(excerptError < excerpt_tolerance)) {
            std::fprintf(stderr, "%s %s: PyTorch excerpt max absolute error %.9g (required < %.9g)\n",
                         device.c_str(), name, excerptError, excerpt_tolerance);
            ++g_failures;
        }
        if (g_failures != before) {
            continue; // Do not load an unverified model or compare against a mismatched reference.
        }

        const ModelVariant variant{.file = model.string(), .format = "onnx", .backend = "", .device = InferenceDevice::Cpu, .precision = ModelPrecision::Float32};
        auto encoder = UniversalBrainEncoder::load(std::span(&variant, 1), {}, InferencePlacement{.threads = encoder_threads, .spinning = false});
        CHECK(encoder.has_value());
        if (!encoder) {
            std::fprintf(stderr, "%s\n", encoder.error().what());
            continue;
        }
        CHECK(encoder->metadata("mne_cpp.size") == size);
        CHECK(encoder->metadata("mne_cpp.device") == device);
        CHECK(encoder->channels() == files["capacity"].to_integer());
        auto same = encoder->encode(refX, refPositions);
        auto native = encoder->encode(*x, positions);
        CHECK(same.has_value() && native.has_value());
        if (!same || !native) {
            continue;
        }
        const Difference sameDifference = difference(*same, refTokens);
        const Difference nativeDifference = difference(*native, refTokens);
        CHECK(sameDifference.maxAbs < same_input_abs_tolerance);
        CHECK(sameDifference.minCosine > cosine_tolerance);
        CHECK(nativeDifference.maxAbs < cpp_input_abs_tolerance);
        CHECK(nativeDifference.minCosine > cosine_tolerance);
        std::printf("%s %s: tokens (%lld, %lld, %lld); same inputs max abs %.2e, max rel %.2e, 1 - min cosine %.1e; "
                    "C++ inputs max abs %.2e, max rel %.2e, 1 - min cosine %.1e\n",
                    device.c_str(),
                    size.c_str(),
                    static_cast<long long>(same->shape(0)),
                    static_cast<long long>(same->shape(1)),
                    static_cast<long long>(same->shape(2)),
                    sameDifference.maxAbs,
                    sameDifference.maxRel,
                    1.0 - sameDifference.minCosine,
                    nativeDifference.maxAbs,
                    nativeDifference.maxRel,
                    1.0 - nativeDifference.minCosine);

        // Core ML where ONNX Runtime offers it: the same file through its execution provider (float32 on the CPU and GPU)
        if (!coreml_requested(size, device)) {
            continue;
        }
        const ModelVariant coremlVariant{.file = model.string(), .format = "onnx", .backend = "", .device = InferenceDevice::CoreMl, .precision = ModelPrecision::Float32};
        VariantPreferences coremlOnly;
        coremlOnly.devices = {InferenceDevice::CoreMl};
        auto coreml = UniversalBrainEncoder::load(std::span(&coremlVariant, 1), coremlOnly, InferencePlacement{.threads = encoder_threads, .spinning = false});
        CHECK(coreml.has_value() && coreml->choice().device == InferenceDevice::CoreMl);
        if (!coreml) {
            continue;
        }
        auto coremlTokens = coreml->encode(refX, refPositions);
        CHECK(coremlTokens.has_value());
        if (!coremlTokens) {
            continue;
        }
        const Difference coremlDifference = difference(*coremlTokens, refTokens);
        CHECK(coremlDifference.maxAbs < coreml_abs_tolerance);
        CHECK(coremlDifference.minCosine > coreml_cosine_tolerance);
        std::printf("%s %s: Core ML, same inputs max abs %.2e, max rel %.2e, 1 - min cosine %.1e\n",
                    device.c_str(),
                    size.c_str(),
                    coremlDifference.maxAbs,
                    coremlDifference.maxRel,
                    1.0 - coremlDifference.minCosine);
    }
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char** argv)
{
    const bool windowsCpu = argc == 2 && std::string_view(argv[1]) == "--windows-cpu";
    if (argc != 1 && !windowsCpu) {
        std::fprintf(stderr, "Usage: test_ml_ubm_encoder_python [--windows-cpu]\n");
        return 1;
    }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const char* fromEnvironment = std::getenv("MNE_CPP_UBM_PARITY_DIR");
    const bool requested = fromEnvironment != nullptr && *fromEnvironment != '\0';
    const std::filesystem::path dir = path_from_utf8(requested ? fromEnvironment : UBM_PARITY_DIR);
    if (!std::filesystem::is_regular_file(dir / "ubm_parity.json")) {
        if (requested || windowsCpu) {
            std::fprintf(stderr, "MNE_CPP_UBM_PARITY_DIR does not contain ubm_parity.json: %s\n", utf8_from_path(dir).c_str());
            return 1;
        }
        std::printf("MNE_TEST_SKIPPED: no Universal Brain Model parity cache in %s; make it with "
                    "src/tests/test_ml_ubm_encoder_python/data/make_ubm_encoder_oracle.py --out <dir>\n",
                    dir.string().c_str());
        return 0;
    }
    CHECK(register_onnx_backend());
    const JSONDocument oracle = read_json(std::filesystem::path(DATA_DIR) / "ubm_encoder_oracle.json");
    const JSONDocument cache = read_json(dir / "ubm_parity.json");
    if (!oracle.is_object() || !cache.is_object() || cache["starts"] != oracle["starts"]) {
        std::fprintf(stderr, "Invalid UBM reference or cache manifest, or mismatched window start times\n");
        return 1;
    }

    const auto reference = windowsCpu ? read_json(std::filesystem::path(DATA_DIR) / "ubm_encoder_windows_cpu.json") : oracle;
    for (const auto* key : {"generator", "versions", "recording", "starts", "window", "seed", "opset", "excerpt_tokens", "excerpt_dims"}) {
        if (!reference.is_object() || reference[key] != oracle[key]) {
            std::fprintf(stderr, "Inconsistent UBM export reference: %s\n", key);
            return 1;
        }
    }
    if (windowsCpu) {
        std::printf("Supplemental Windows CPU export check. Cross-platform reference parity is a separate test.\n");
    }
    auto raw = read_raw(resource_path("data") / "MNE-sample-data/MEG/sample/sample_audvis_raw.fif");
    CHECK(raw.has_value());
    if (!raw) {
        return 1;
    }
    Eigen::MatrixXd all;
    Eigen::MatrixXd times;
    if (!raw->read_raw_segment(all, times)) {
        std::fprintf(stderr, "Cannot read the sample recording for UBM parity\n");
        return 1;
    }

    compare_device("eeg", UniversalBrainDevice::Eeg, oracle, reference, cache, dir, *raw, all);
    compare_device("meg", UniversalBrainDevice::Meg, oracle, reference, cache, dir, *raw, all);

    if (g_failures > 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("All checks passed\n");
    return 0;
}
