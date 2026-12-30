//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_ml_inference_backends.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests the backend descriptions, the variant chooser and loading one model on every registered backend.
 *
 * A fake backend registered here reads a linear layer from a text file; ONNX Runtime (mne_ml_onnx, where it is
 * built) reads the same layer from data/linear.onnx (data/make_linear.py). The same call,
 * InferenceBackendRegistry::load(ModelVariant), runs it through every registered backend, and each result equals
 * the closed form y = x W + b. The chooser is tested on synthetic descriptions: ranking by device, fallback to
 * the CPU, unavailable devices, unknown formats and ties. Without Qt.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/ml/backend_description.h>
#include <mne/ml/bound_inference.h>
#include <mne/ml/inference_backend_registry.h>
#include <mne/ml/inference_model.h>
#include <mne/ml/inference_tensor.h>
#include <mne/ml/model_variant.h>
#ifdef MNE_USE_ONNXRUNTIME
#include <mne/ml/backends/onnx/onnx_backend.h>
#include <mne/ml/backends/onnx/onnx_model.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

int g_failures = 0;

#define CHECK(condition)                                                                       \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (false)

// The layer of data/make_linear.py: y = x W + b, W 3 x 2 (row-major), b 2
constexpr std::array<float, 6> kWeights{0.5f, -1.25f, 2.0f, 0.75f, -0.25f, 1.5f};
constexpr std::array<float, 2> kBias{0.125f, -0.5f};
constexpr std::array<float, 6> kInput{1.0f, 2.0f, 0.5f, 0.0f, -1.0f, 1.5f};

bool contains(const std::string& text, std::string_view part)
{
    return text.find(part) != std::string::npos;
}

/** The closed form x W + b in double precision, row-major [rows, 2]. */
std::vector<double> closed_form(const std::array<float, 6>& x)
{
    std::vector<double> y(4);
    for (std::size_t r = 0; r < 2; ++r) {
        for (std::size_t c = 0; c < 2; ++c) {
            double sum = kBias[c];
            for (std::size_t k = 0; k < 3; ++k) {
                sum += static_cast<double>(x[r * 3 + k]) * kWeights[k * 2 + c];
            }
            y[r * 2 + c] = sum;
        }
    }
    return y;
}

/** The largest absolute difference between @p model's prediction on kInput and the closed form; infinity on failure. */
double prediction_error(const InferenceModel& model)
{
    std::array<float, 6> x = kInput;
    const InferenceTensor y = model.predict(InferenceTensor::view(x.data(), {2, 3}));
    if (y.shape() != std::vector<int64_t>({2, 2})) {
        return INFINITY;
    }
    const std::vector<double> expected = closed_form(kInput);
    double error = 0.0;
    for (std::size_t i = 0; i < expected.size(); ++i) {
        error = std::max(error, std::abs(static_cast<double>(y.data()[i]) - expected[i]));
    }
    return error;
}

//=============================================================================================================
// The fake backend: a linear layer in a text file ("linear 3 2" then W row-major, then b). Its description lists a
// Vulkan device as available that fails to start, so loading on it falls back to the CPU.

class LinearModel : public InferenceModel
{
public:
    InferenceTensor predict(const InferenceTensor& input) const override
    {
        const int64_t rows = input.shape(0);
        std::vector<float> y(static_cast<std::size_t>(rows * m_outputs));
        for (int64_t r = 0; r < rows; ++r) {
            for (int64_t c = 0; c < m_outputs; ++c) {
                float sum = m_bias[static_cast<std::size_t>(c)];
                for (int64_t k = 0; k < m_inputs; ++k) {
                    sum += input.data()[r * m_inputs + k] * m_weights[static_cast<std::size_t>(k * m_outputs + c)];
                }
                y[static_cast<std::size_t>(r * m_outputs + c)] = sum;
            }
        }
        return InferenceTensor(std::move(y), {rows, m_outputs});
    }
    bool save(const std::string& /*path*/) const override
    {
        return false;
    }
    bool load(const std::string& path) override
    {
        std::ifstream file(path);
        std::string magic;
        if (!(file >> magic >> m_inputs >> m_outputs) || magic != "linear" || m_inputs <= 0 || m_outputs <= 0) {
            return false;
        }
        m_weights.resize(static_cast<std::size_t>(m_inputs * m_outputs));
        m_bias.resize(static_cast<std::size_t>(m_outputs));
        for (float& w : m_weights) {
            file >> w;
        }
        for (float& b : m_bias) {
            file >> b;
        }
        return static_cast<bool>(file);
    }
    Expected<void> load_variant(const ModelVariant& variant, InferenceDevice device) override
    {
        if (device == InferenceDevice::Vulkan) {
            return fail(ErrorCode::Unsupported, "no Vulkan device");
        }
        return InferenceModel::load_variant(variant, device);
    }
    std::string modelType() const override
    {
        return "linear";
    }
    ModelTask taskType() const override
    {
        return ModelTask::Regression;
    }

private:
    int64_t m_inputs = 0;
    int64_t m_outputs = 0;
    std::vector<float> m_weights;
    std::vector<float> m_bias;
};

BackendDescription linear_description()
{
    BackendDescription description;
    description.name = "linear";
    description.version = "1.0";
    description.formats = {"Linear"};
    description.extensions = {".LINEAR"};
    description.devices = {{InferenceDevice::Cpu, true, "cpu"}, {InferenceDevice::Vulkan, true, "vulkan"}, {InferenceDevice::Metal, false, "metal"}};
    description.precisions = {ModelPrecision::Float32};
    description.portable_files = true;
    return description;
}

void write_linear(const std::filesystem::path& path)
{
    std::ofstream file(path);
    file << "linear 3 2\n";
    for (const float w : kWeights) {
        file << w << ' ';
    }
    file << '\n';
    for (const float b : kBias) {
        file << b << ' ';
    }
    file << '\n';
}

//=============================================================================================================

/** A backend description for the chooser tests. */
BackendDescription description(std::string name, const std::string& format, std::vector<DeviceSupport> devices, std::vector<ModelPrecision> precisions, bool portable)
{
    BackendDescription d;
    d.name = std::move(name);
    d.version = "0";
    d.formats = {format};
    d.extensions = {"." + format};
    d.devices = std::move(devices);
    d.precisions = std::move(precisions);
    d.portable_files = portable;
    return d;
}

//=============================================================================================================

void test_names()
{
    for (const InferenceDevice device : VariantPreferences::default_device_order()) {
        CHECK(inference_device_from_name(inference_device_name(device)) == device);
    }
    CHECK(inference_device_name(InferenceDevice::CoreMl) == "CoreML");
    CHECK(inference_device_from_name("coreml") == InferenceDevice::CoreMl);
    CHECK(!inference_device_from_name("TPU"));
    for (const ModelPrecision precision : {ModelPrecision::Float64, ModelPrecision::Float32, ModelPrecision::Float16, ModelPrecision::BFloat16, ModelPrecision::Int8}) {
        CHECK(model_precision_from_name(model_precision_name(precision)) == precision);
    }
    CHECK(model_precision_from_name("INT8") == ModelPrecision::Int8);
    CHECK(!model_precision_from_name("int4"));
    CHECK(VariantPreferences{}.devices.back() == InferenceDevice::Cpu);

    const BackendDescription d = linear_description();
    CHECK(d.is_available(InferenceDevice::Vulkan));
    CHECK(!d.is_available(InferenceDevice::Metal));
    CHECK(!d.is_available(InferenceDevice::Cuda));
    CHECK(d.reads_format("linear") && !d.reads_format("onnx"));
    CHECK(d.claims_extension(".linear") && !d.claims_extension(".onnx"));
    CHECK(d.runs_precision(ModelPrecision::Float32) && !d.runs_precision(ModelPrecision::Int8));
}

//=============================================================================================================

void test_ranking()
{
    // alpha and gamma read ONNX files on every device they have (portable); beta reads .pte files lowered to a device
    const std::vector<BackendDescription> backends{
        description("alpha", "onnx", {{InferenceDevice::Cpu, true, {}}, {InferenceDevice::Cuda, true, {}}, {InferenceDevice::CoreMl, false, {}}},
                    {ModelPrecision::Float32, ModelPrecision::Float16}, true),
        description("beta", "pte", {{InferenceDevice::Cpu, true, {}}, {InferenceDevice::CoreMl, true, {}}}, {ModelPrecision::Float32}, false),
        description("gamma", "onnx", {{InferenceDevice::Cpu, true, {}}, {InferenceDevice::Cuda, true, {}}}, {ModelPrecision::Float32}, true),
    };
    const std::vector<ModelVariant> variants{
        {.file = "m.onnx"},
        {.file = "m.onnx", .device = InferenceDevice::Cuda},
        {.file = "m_fp16.onnx", .device = InferenceDevice::CoreMl, .precision = ModelPrecision::Float16},
        {.file = "m.pte", .device = InferenceDevice::CoreMl},
        {.file = "m.mnn"},
        {.file = "m.onnx", .backend = "delta"},
    };

    // Device first (CUDA before Core ML before the CPU), own variants before fallbacks, then precision, backend, order
    const auto ranked = rank_variants(variants, backends);
    CHECK(ranked.has_value());
    if (ranked) {
        const std::vector<std::tuple<std::size_t, std::string, InferenceDevice>> expected{
            {1, "alpha", InferenceDevice::Cuda},
            {1, "gamma", InferenceDevice::Cuda},
            {3, "beta", InferenceDevice::CoreMl},
            {0, "alpha", InferenceDevice::Cpu},
            {0, "gamma", InferenceDevice::Cpu},
            {1, "alpha", InferenceDevice::Cpu},
            {1, "gamma", InferenceDevice::Cpu},
            {2, "alpha", InferenceDevice::Cpu},
        };
        CHECK(ranked->size() == expected.size());
        for (std::size_t i = 0; i < std::min(ranked->size(), expected.size()); ++i) {
            const VariantChoice& choice = (*ranked)[i];
            CHECK(std::tuple(choice.variant, choice.backend, choice.device) == expected[i]);
        }
        const std::string& reason = ranked->front().reason;
        CHECK(contains(reason, "m.onnx (CUDA, float32) on CUDA with alpha 0: choice 1 of 8"));
        CHECK(contains(reason, "TensorRT > CUDA > CoreML > Metal > DirectML > Vulkan > WebGPU > CPU"));
        CHECK(contains(reason, "m_fp16.onnx (CoreML, float16): CoreML is not available in alpha"));
        CHECK(contains(reason, "m_fp16.onnx (CoreML, float16): gamma does not run float16"));
        CHECK(contains(reason, "m.mnn (CPU, float32): no registered backend reads '.mnn' files"));
        CHECK(contains(reason, "the backend 'delta' is not registered"));
        CHECK(contains(ranked->back().reason, "a variant for another device run on the CPU"));
        CHECK(!contains((*ranked)[3].reason, "another device"));
    }

    // Preferred backends come first among equal devices
    VariantPreferences gammaFirst;
    gammaFirst.backends = {"gamma"};
    const auto byBackend = rank_variants(variants, backends, gammaFirst);
    CHECK(byBackend && byBackend->front().backend == "gamma" && byBackend->front().device == InferenceDevice::Cuda);

    // A device that is not preferred is not chosen; the CPU is ranked last when the preferences leave it out
    VariantPreferences coreMlOnly;
    coreMlOnly.devices = {InferenceDevice::CoreMl, InferenceDevice::CoreMl};
    const auto byDevice = rank_variants(variants, backends, coreMlOnly);
    CHECK(byDevice && byDevice->front().variant == 3 && byDevice->front().device == InferenceDevice::CoreMl);
    CHECK(byDevice && std::ranges::none_of(*byDevice, [](const VariantChoice& c) { return c.device == InferenceDevice::Cuda; }));
    CHECK(byDevice && byDevice->back().device == InferenceDevice::Cpu);
    CHECK(byDevice && contains(byDevice->front().reason, "m.onnx (CUDA, float32): CUDA is not among the preferred devices"));
    CHECK(byDevice && contains(byDevice->front().reason, "(devices CoreML > CPU)"));

    // Ties: the more precise variant, then the earlier backend, then the earlier variant
    const std::vector<ModelVariant> twins{{.file = "a.onnx", .precision = ModelPrecision::Float16}, {.file = "b.onnx"}, {.file = "c.onnx"}};
    const auto tied = rank_variants(twins, backends);
    CHECK(tied && tied->size() == 5);
    CHECK(tied && (*tied)[0].variant == 1 && (*tied)[0].backend == "alpha");
    CHECK(tied && (*tied)[1].variant == 2 && (*tied)[1].backend == "alpha");
    CHECK(tied && (*tied)[2].variant == 1 && (*tied)[2].backend == "gamma");
    CHECK(tied && (*tied)[4].variant == 0);
    const auto again = rank_variants(twins, backends);
    CHECK(tied && again && std::ranges::equal(*tied, *again, [](const VariantChoice& a, const VariantChoice& b) {
              return a.variant == b.variant && a.backend == b.backend && a.device == b.device && a.reason == b.reason;
          }));

    // A variant lowered to a device the backend does not offer, with no file it can run elsewhere: nothing to run
    std::vector<BackendDescription> noCoreMl = backends;
    noCoreMl[1].devices = {{InferenceDevice::Cpu, true, {}}, {InferenceDevice::CoreMl, false, {}}};
    const std::vector<ModelVariant> lowered{{.file = "m.pte", .device = InferenceDevice::CoreMl}};
    const auto none = rank_variants(lowered, noCoreMl);
    CHECK(!none && none.error().code == ErrorCode::Unsupported);
    CHECK(!none && contains(none.error().what(), "CoreML is not available in beta, which runs the file only there"));

    // An explicit format or backend
    const auto byFormat = rank_variants(std::vector<ModelVariant>{{.file = "weights.bin", .format = "PTE"}}, backends);
    CHECK(byFormat && byFormat->front().backend == "beta");
    const auto unknownFormat = rank_variants(std::vector<ModelVariant>{{.file = "weights.bin", .format = "mnn"}}, backends);
    CHECK(!unknownFormat && contains(unknownFormat.error().what(), "no registered backend reads the format 'mnn'"));
    const auto wrongBackend = rank_variants(std::vector<ModelVariant>{{.file = "m.pte", .backend = "alpha"}}, backends);
    CHECK(!wrongBackend && contains(wrongBackend.error().what(), "the backend 'alpha' does not read '.pte'"));
    const auto namedBackend = rank_variants(std::vector<ModelVariant>{{.file = "m.onnx", .backend = "gamma"}}, backends);
    CHECK(namedBackend && namedBackend->size() == 1 && namedBackend->front().backend == "gamma");

    // No variants, no backends
    CHECK(rank_variants({}, backends).error().code == ErrorCode::InvalidArgument);
    CHECK(rank_variants(variants, {}).error().code == ErrorCode::Unsupported);
}

//=============================================================================================================

void test_registry(const TemporaryDirectory& dir)
{
    InferenceBackendRegistry& registry = InferenceBackendRegistry::instance();
    auto factory = [] {
        return std::make_unique<LinearModel>();
    };
    CHECK(registry.add(linear_description(), factory));
    CHECK(!registry.add(linear_description(), factory));
    BackendDescription unnamed = linear_description();
    unnamed.name.clear();
    CHECK(!registry.add(unnamed, factory));
    BackendDescription noFactory = linear_description();
    noFactory.name = "no_factory";
    CHECK(!registry.add(noFactory, {}));
    BackendDescription noCpu = linear_description();
    noCpu.name = "no_cpu";
    noCpu.devices = {{InferenceDevice::Cpu, false, {}}, {InferenceDevice::Vulkan, true, {}}};
    CHECK(!registry.add(noCpu, factory));
    CHECK(registry.contains("linear") && !registry.contains("no_cpu"));
    const std::vector<std::string> names = registry.names();
    CHECK(std::ranges::find(names, "linear") != names.end());
    CHECK(registry.create("linear")->modelType() == "linear");
    CHECK(registry.create("none") == nullptr);
    const auto described = registry.description("linear");
    CHECK(described && described->formats == std::vector<std::string>{"linear"} && described->extensions == std::vector<std::string>{".linear"});
    CHECK(!registry.description("none"));
    CHECK(registry.descriptions().size() == registry.names().size());

    // A backend whose factory makes no model fails to load, with the reason
    BackendDescription empty = linear_description();
    empty.name = "empty";
    empty.formats = {"empty"};
    empty.extensions = {".empty"};
    CHECK(registry.add(empty, [] { return std::unique_ptr<InferenceModel>(); }));

    const std::filesystem::path good = dir.file_path("layer.Linear");
    write_linear(good);
    const std::filesystem::path bad = dir.file_path("bad.linear");
    std::ofstream(bad) << "not a layer\n";
    const std::filesystem::path unknown = dir.file_path("model.unknown");
    std::ofstream(unknown) << "\n";

    // A file no registered backend loads, a missing file and one the backend refuses are errors, not exceptions
    const auto unsupported = registry.load(utf8_from_path(unknown));
    CHECK(!unsupported && unsupported.error().code == ErrorCode::Unsupported && contains(unsupported.error().what(), "'.unknown'"));
    const auto missing = registry.load(utf8_from_path(dir.file_path("missing.linear")));
    CHECK(!missing && missing.error().code == ErrorCode::Io && contains(missing.error().what(), "does not exist"));
    const auto refused = registry.load(utf8_from_path(bad));
    CHECK(!refused && refused.error().code == ErrorCode::Format && contains(refused.error().what(), "the linear backend cannot load the model"));
    CHECK(registry.load(std::span<const ModelVariant>{}).error().code == ErrorCode::InvalidArgument);
    const std::filesystem::path emptyFile = dir.file_path("model.empty");
    std::ofstream(emptyFile) << "\n";
    const auto noModel = registry.load(utf8_from_path(emptyFile));
    CHECK(!noModel && noModel.error().code == ErrorCode::Format && contains(noModel.error().what(), "the empty backend creates no model"));

    // Extensions compare case-insensitively; a backend without metadata returns none
    const auto loaded = registry.load(utf8_from_path(good));
    CHECK(loaded && (*loaded)->modelType() == "linear" && (*loaded)->metadata("classes").empty() && (*loaded)->device() == InferenceDevice::Cpu);
    if (loaded) {
        // An offline-only backend must decline prebound streaming without losing the loaded model.
        CHECK((*loaded)->input_ports().empty() && (*loaded)->output_ports().empty());
        const auto binding = (*loaded)->bind({}, {}, InferencePlacement{});
        CHECK(!binding && binding.error().code == ErrorCode::Unsupported);
        CHECK(prediction_error(**loaded) < 1e-6);
    }

    // A device that fails to start falls back to the CPU, and the reason says so
    const auto vulkan = registry.load(ModelVariant{.file = utf8_from_path(good), .device = InferenceDevice::Vulkan});
    CHECK(vulkan && vulkan->choice.device == InferenceDevice::Cpu && vulkan->model->device() == InferenceDevice::Cpu);
    CHECK(vulkan && contains(vulkan->choice.reason, "after failing: ") && contains(vulkan->choice.reason, "on Vulkan with linear: no Vulkan device"));
    CHECK(vulkan && prediction_error(*vulkan->model) < 1e-6);

    // An unavailable device is not tried: the CPU runs the portable file and the reason names the device
    const auto metal = registry.load(ModelVariant{.file = utf8_from_path(good), .device = InferenceDevice::Metal});
    CHECK(metal && metal->choice.device == InferenceDevice::Cpu && contains(metal->choice.reason, "Metal is not available in linear"));
    CHECK(metal && !contains(metal->choice.reason, "after failing"));

    // The ranking of the registry is that of rank_variants() on its descriptions
    const std::vector<ModelVariant> both{{.file = utf8_from_path(good)}, {.file = utf8_from_path(good), .device = InferenceDevice::Vulkan}};
    const auto ranked = registry.rank(both);
    CHECK(ranked && ranked->front().device == InferenceDevice::Vulkan && ranked->front().variant == 1);
    const auto fellBack = registry.load(both);
    CHECK(fellBack && fellBack->choice.variant == 0 && fellBack->choice.device == InferenceDevice::Cpu);
}

//=============================================================================================================

void test_every_backend(const TemporaryDirectory& dir)
{
#ifdef MNE_USE_ONNXRUNTIME
    CHECK(register_onnx_backend());
#endif
    InferenceBackendRegistry& registry = InferenceBackendRegistry::instance();
    const std::filesystem::path layer = dir.file_path("every.linear");
    write_linear(layer);

    // One model, one call, every registered backend: each result equals the closed form
    int ran = 0;
    for (const std::string& name : registry.names()) {
        std::string file;
        if (name == "linear") {
            file = utf8_from_path(layer);
        } else if (name == "onnx") {
            file = MNE_ML_BACKENDS_TEST_DATA "/linear.onnx";
        }
        if (name == "empty") {
            continue;
        }
        CHECK(!file.empty());
        const auto loaded = registry.load(ModelVariant{.file = file, .backend = name});
        CHECK(loaded && loaded->choice.backend == name && loaded->model->modelType() == name);
        if (loaded) {
            const double error = prediction_error(*loaded->model);
            std::printf("%-8s %s: max |y - (x W + b)| = %g\n", name.c_str(), loaded->choice.reason.c_str(), error);
            CHECK(error < 1e-6);
            ++ran;
        }
    }
    CHECK(ran == static_cast<int>(registry.names().size()) - 1);
#ifdef MNE_USE_ONNXRUNTIME
    CHECK(ran == 2);
#endif
}

//=============================================================================================================

#ifdef MNE_USE_ONNXRUNTIME
void test_onnx_devices()
{
    InferenceBackendRegistry& registry = InferenceBackendRegistry::instance();
    const std::string file = MNE_ML_BACKENDS_TEST_DATA "/linear.onnx";
    const auto onnx = registry.description("onnx");
    CHECK(onnx && onnx->is_available(InferenceDevice::Cpu) && onnx->portable_files && onnx->streaming_state && onnx->dynamic_shapes);
    CHECK(onnx && onnx->version == ONNXModel::backend_description().version && !onnx->version.empty());
    if (!onnx) {
        return;
    }

    // Every device the runtime offers runs the layer, or falls back to the CPU with the reason; equal within float32
    for (const DeviceSupport& device : onnx->devices) {
        const auto loaded = registry.load(ModelVariant{.file = file, .device = device.device});
        CHECK(loaded.has_value());
        if (!loaded) {
            continue;
        }
        const double error = prediction_error(*loaded->model);
        std::printf("onnx %-8s offered=%d -> %s: max error %g\n", std::string(inference_device_name(device.device)).c_str(), device.available ? 1 : 0,
                    std::string(inference_device_name(loaded->model->device())).c_str(), error);
        CHECK(error < 1e-5);
        CHECK(loaded->model->device() == loaded->choice.device);
        if (!device.available) {
            CHECK(loaded->choice.device == InferenceDevice::Cpu);
            CHECK(contains(loaded->choice.reason, std::string(inference_device_name(device.device)) + " is not available in onnx"));
        } else if (loaded->choice.device != device.device) {
            CHECK(contains(loaded->choice.reason, "after failing"));
        }

        // Per-block inference binds its own CPU session whatever the device, as InferenceStream expects
        std::array<float, 6> x = kInput;
        std::array<float, 4> y{};
        const std::array<TensorBinding, 1> inputs{TensorBinding{"x", {2, 3}, TensorElement::Float32, x.data()}};
        const std::array<TensorBinding, 1> outputs{TensorBinding{"y", {2, 2}, TensorElement::Float32, y.data()}};
        auto bound = loaded->model->bind(inputs, outputs, InferencePlacement{});
        CHECK(bound && (*bound)->run());
        const std::vector<double> expected = closed_form(kInput);
        for (std::size_t i = 0; i < y.size(); ++i) {
            CHECK(std::abs(static_cast<double>(y[i]) - expected[i]) < 1e-6);
        }
    }

    // Devices ONNX Runtime has no provider for, and a missing file, are error values of the model
    ONNXModel model;
    const auto metal = model.load_variant(ModelVariant{.file = file}, InferenceDevice::Metal);
    CHECK(!metal && metal.error().code == ErrorCode::Unsupported && contains(metal.error().what(), "no execution provider for Metal"));
    CHECK(!model.isLoaded());
    const auto missing = model.load_variant(ModelVariant{.file = "/nonexistent/linear.onnx"}, InferenceDevice::Cpu);
    CHECK(!missing && missing.error().code == ErrorCode::Io);
    const auto loaded = model.load_variant(ModelVariant{.file = file}, InferenceDevice::Cpu);
    CHECK(loaded.has_value() && model.isLoaded() && model.device() == InferenceDevice::Cpu && prediction_error(model) < 1e-6);
    // Asked directly, every device either runs the layer or is an Unsupported error value, whatever the build offers
    for (const InferenceDevice device : VariantPreferences::default_device_order()) {
        ONNXModel direct;
        const auto result = direct.load_variant(ModelVariant{.file = file}, device);
        CHECK(result ? direct.device() == device && prediction_error(direct) < 1e-5 : result.error().code == ErrorCode::Unsupported && !direct.isLoaded());
    }

    // A failed load keeps the session that was loaded
    CHECK(!model.load_variant(ModelVariant{.file = file}, InferenceDevice::Vulkan) && model.isLoaded() && prediction_error(model) < 1e-6);

    // The ports as the file declares them: the batch is left open (-1)
    const std::vector<TensorPort> inputPorts = model.input_ports();
    const std::vector<TensorPort> outputPorts = model.output_ports();
    CHECK(inputPorts.size() == 1 && inputPorts[0].name == "x" && inputPorts[0].shape == (std::vector<std::int64_t>{-1, 3}) && inputPorts[0].element == TensorElement::Float32);
    CHECK(outputPorts.size() == 1 && outputPorts[0].name == "y" && outputPorts[0].shape == (std::vector<std::int64_t>{-1, 2}) && outputPorts[0].element == TensorElement::Float32);
    CHECK(model.metadata("mne_cpp.model").empty());

    // Buffers that do not fit the model are refused with the reason, before a session is made
    std::array<float, 6> x = kInput;
    std::array<float, 4> y{};
    std::array<double, 6> x64{};
    const TensorBinding input{"x", {2, 3}, TensorElement::Float32, x.data()};
    const TensorBinding output{"y", {2, 2}, TensorElement::Float32, y.data()};
    auto refusal = [&model](std::span<const TensorBinding> in, std::span<const TensorBinding> out) {
        auto bound = model.bind(in, out, InferencePlacement{});
        return bound ? std::string() : std::string(bound.error().what());
    };
    const std::array<TensorBinding, 1> outputs{output};
    CHECK(contains(refusal({}, outputs), "binds 0 inputs; the model has 1"));
    CHECK(contains(refusal(std::array{input}, {}), "no output of"));
    CHECK(contains(refusal(std::array{TensorBinding{"z", {2, 3}, TensorElement::Float32, x.data()}}, outputs), "has no input 'z'"));
    CHECK(contains(refusal(std::array{input}, std::array{TensorBinding{"w", {2, 2}, TensorElement::Float32, y.data()}}), "has no output 'w'"));
    for (const TensorBinding& unfit : {TensorBinding{"x", {2, 4}, TensorElement::Float32, x.data()}, TensorBinding{"x", {2, 3, 1}, TensorElement::Float32, x.data()},
                                       TensorBinding{"x", {-1, 3}, TensorElement::Float32, x.data()}, TensorBinding{"x", {2, 3}, TensorElement::Float64, x64.data()},
                                       TensorBinding{"x", {2, 3}, TensorElement::Float32, nullptr}}) {
        CHECK(contains(refusal(std::array{unfit}, outputs), "the buffer of input 'x' does not match its shape or element type"));
    }
    CHECK(refusal(std::array{input}, outputs).empty());

    // A model without a file has no ports, no metadata, binds nothing and predicts nothing
    const ONNXModel empty;
    CHECK(!empty.isLoaded() && empty.input_ports().empty() && empty.output_ports().empty() && empty.metadata("mne_cpp.model").empty());
    const auto unbound = empty.bind(std::array{input}, outputs, InferencePlacement{});
    CHECK(!unbound && unbound.error().code == ErrorCode::Unsupported);
    bool threw = false;
    try {
        static_cast<void>(empty.predict(InferenceTensor::view(x.data(), {2, 3})));
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}
#endif

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    const TemporaryDirectory dir("test_ml_inference_backends");
    CHECK(dir.is_valid());
    test_names();
    test_ranking();
    test_registry(dir);
    test_every_backend(dir);
#ifdef MNE_USE_ONNXRUNTIME
    test_onnx_devices();
#endif
    if (g_failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("All checks passed\n");
    return 0;
}
