//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    ML library: tensors, ONNX inference through the InferenceModel interface, and the Python trainer.
 *
 * Registers the ONNX backend of mne_ml_onnx, loads a bundled two-class softmax(x W + b) ONNX model (written by
 * data/make_fixture.py) through InferenceBackendRegistry, runs it on two rows and compares the probabilities with
 * the NumPy closed form, loads the best of its variants for the hardware (an ONNX Runtime execution provider, the
 * CPU last), then runs a short Python script through ModelTrainer. Without ONNX Runtime, loading the model is an
 * Unsupported error. Exits non-zero on any mismatch.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/math/math.h>
#include <mne/ml/ml.h>
#include <mne/viz/viz.h>
#ifdef MNE_USE_ONNXRUNTIME
#include <mne/ml/backends/onnx/ml_onnx.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    bool ok = true;

    //! [tensor_usage]
    const float features[]{1.0f, 0.0f, 2.0f, -1.0f, 0.5f, 1.5f}; // column-major
    const MatrixView<const float> inputs(features, 2, 3);
    InferenceTensor batch(inputs);             // owning row-major copy, shape {2, 3}
    InferenceTensor flat = batch.reshape({6}); // shares the buffer
    auto rows = batch.matrix();                // zero-copy row-major view
    const auto copy = batch.toDoubleMatrix();  // independent column-major copy
    //! [tensor_usage]
    ok &= expect(batch.shape() == std::vector<int64_t>({2, 3}) && flat.ndim() == 1 && flat.data()[4] == -1.0f && rows[1, 2] == 1.5f && std::equal(std::begin(features), std::end(features), copy.data_handle()),
                 "InferenceTensor: {2, 3} round trip, reshape shares data, matrix() borrows it");

#ifdef MNE_USE_ONNXRUNTIME
    //! [inference_backend_usage]
    register_onnx_backend(); // mne_ml_onnx: once per program, before the first model is loaded
    const Expected<std::unique_ptr<InferenceModel>> found = InferenceBackendRegistry::instance().load(MNE_EX_ML_DATA_DIR "/affine_softmax.onnx");
    //! [inference_backend_usage]
    ok &= expect(found && (*found)->modelType() == "onnx" && (*found)->metadata("classes") == "rest,task",
                 "InferenceBackendRegistry: after register_onnx_backend(), .onnx files load as InferenceModel");

    //! [onnx_model_usage]
    std::unique_ptr<InferenceModel> model = std::make_unique<ONNXModel>();
    const bool loaded = model->load(MNE_EX_ML_DATA_DIR "/affine_softmax.onnx");
    const InferenceTensor probabilities = loaded ? model->predict(batch) : InferenceTensor{}; // shape {2, 2}, one row per sample
    const std::string classes = model->metadata("classes");
    //! [onnx_model_usage]
    // NumPy: softmax(x @ W + b) = [[0.6681878, 0.33181223], [0.00235232, 0.9976477]]
    const auto matchesNumpy = [](const InferenceTensor& result, float tolerance) {
        constexpr float expected[]{0.6681878f, 0.33181223f, 0.00235232f, 0.9976477f}; // tensor row order
        return result.shape() == std::vector<int64_t>{2, 2} &&
            std::equal(std::begin(expected), std::end(expected), result.data(), [tolerance](float a, float b) { return std::abs(a - b) < tolerance; });
    };
    if (!loaded || probabilities.shape() != std::vector<int64_t>{2, 2}) {
        std::println("  FAIL ONNXModel: expected two rows of two probabilities");
        return EXIT_FAILURE;
    }
    const auto output = probabilities.matrix();
    ok &= expect(model->modelType() == "onnx" && matchesNumpy(probabilities, 1e-6f) && classes == "rest,task",
                 std::format("ONNXModel: p(task) = {:g}, {:g} match NumPy; classes '{}'", output[0, 1], output[1, 1], classes));

    //! [ml_onnx_figure]
    // One batch of rows on the line through the two example tensors, x(s) = (1 - s) row 0 + s row 1, against
    // softmax(x W + b) computed here with the weights of data/make_fixture.py
    constexpr std::size_t kRows = 81;
    InferenceTensor sweep(std::vector<float>(kRows * 3), {kRows, 3});
    auto samples = sweep.matrix();
    std::vector<double> position(kRows);
    for (std::size_t i = 0; i < kRows; ++i) {
        position[i] = -1.0 + 3.0 * i / (kRows - 1);
        const auto s = static_cast<float>(position[i]);
        for (std::size_t j = 0; j < inputs.extent(1); ++j) {
            samples[i, j] = (1.0f - s) * inputs[0, j] + s * inputs[1, j];
        }
    }
    const InferenceTensor predictions = model->predict(sweep);
    const bool sameShape = predictions.shape() == std::vector<int64_t>{kRows, 2};
    float sweepError = -1.0f;
    if (sameShape) {
        const auto predicted = predictions.matrix();
        std::vector<double> rest(kRows), task(kRows), referenceRest(kRows), referenceTask(kRows);
        sweepError = 0.0f;
        for (std::size_t i = 0; i < kRows; ++i) {
            const float a = samples[i, 0] + 0.5f * samples[i, 1] - 2.0f * samples[i, 2] + 0.1f;
            const float b = -samples[i, 0] + 0.25f * samples[i, 1] + 2.0f * samples[i, 2] - 0.1f;
            const float ea = std::exp(a - std::max(a, b));
            const float eb = std::exp(b - std::max(a, b));
            const float pRest = ea / (ea + eb);
            const float pTask = eb / (ea + eb);
            if (!std::isfinite(predicted[i, 0]) || !std::isfinite(predicted[i, 1])) {
                std::println("  FAIL ONNXModel: non-finite probability at row {}", i);
                return EXIT_FAILURE;
            }
            rest[i] = predicted[i, 0];
            task[i] = predicted[i, 1];
            referenceRest[i] = pRest;
            referenceTask[i] = pTask;
            sweepError = std::max({sweepError, std::abs(predicted[i, 0] - pRest), std::abs(predicted[i, 1] - pTask)});
        }
        const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
        const viz::Font font{"", 0.0, 13.0};
        viz::LineChart chart;
        chart.set_title("affine_softmax.onnx on the line through the two example rows");
        chart.set_x_label("s, input = (1 - s) row 0 + s row 1");
        chart.set_y_label("probability");
        chart.add_series(position, rest, "ONNX p(rest)", viz::Color{70, 130, 180});
        chart.add_series(position, task, "ONNX p(task)", viz::Color{85, 168, 104});
        chart.add_series(position, referenceRest, "softmax(x W + b), rest", viz::Color{200, 60, 40}, viz::LineStyle::Dash);
        chart.add_series(position, referenceTask, "softmax(x W + b), task", viz::Color{120, 30, 20}, viz::LineStyle::Dash);
        viz::FigureWriter::save(chart.render(900, 460, metrics, font), "onnx_vs_reference",
                                std::format("Class probabilities of the ONNX model (solid) for inputs between and beyond the two example "
                                            "rows (s = 0 and 1) lie on the reference softmax(x W + b) (dashed); max difference {:.2g}.",
                                            sweepError));
    }
    ok &= expect(sameShape && sweepError < 1e-6f, std::format("ONNXModel on {} rows matches softmax(x W + b): max error {:g}", kRows, sweepError));
    //! [ml_onnx_figure]

    //! [model_variant_usage]
    // The variants of a model; the registry loads the best one the backends and the hardware run, the CPU last
    const std::vector<ModelVariant> variants{
        {.file = MNE_EX_ML_DATA_DIR "/affine_softmax.onnx", .device = InferenceDevice::CoreMl},
        {.file = MNE_EX_ML_DATA_DIR "/affine_softmax.onnx", .device = InferenceDevice::Cuda},
        {.file = MNE_EX_ML_DATA_DIR "/affine_softmax.onnx"},
    };
    const Expected<LoadedModel> best = InferenceBackendRegistry::instance().load(variants);
    const std::optional<BackendDescription> onnx = InferenceBackendRegistry::instance().description("onnx");
    // best->choice.reason: the variant, backend and device, and why (for logs and the Models panel)
    //! [model_variant_usage]
    const bool onOffered = best && onnx && onnx->is_available(best->choice.device) && best->model->device() == best->choice.device;
    ok &= expect(onOffered && matchesNumpy(best->model->predict(batch), 1e-5f),
                 "InferenceBackendRegistry: the best variant runs on a device ONNX Runtime offers and matches NumPy");
#else
    const Expected<std::unique_ptr<InferenceModel>> missing = InferenceBackendRegistry::instance().load(MNE_EX_ML_DATA_DIR "/affine_softmax.onnx");
    ok &= expect(!missing && missing.error().code == ErrorCode::Unsupported,
                 "InferenceBackendRegistry: without mne_ml_onnx no backend loads .onnx files (Unsupported)");
    std::println("  skip  ONNXModel (built without ONNX Runtime)");
#endif

    //! [model_trainer_usage]
    const TemporaryDirectory dir("ex_ml");
    const std::filesystem::path script = dir.file_path("train.py");
    const bool written = write_text_file(script, "import sys\nprint('trained on', sys.argv[1], 'epochs')\n").has_value();
    ModelTrainer trainer; // runs python3; a venv and pip install are configured via mne::PythonRunnerConfig
    const mne::PythonRunnerResult result = trainer.run(utf8_from_path(script), {"5"});
    //! [model_trainer_usage]
    if (trainer.runner().is_python_available()) {
        ok &= expect(written && result.success && result.std_out == "trained on 5 epochs" && trainer.check_prerequisites({"json", "no_such_package_xyz"}) == mne::StringList{"no_such_package_xyz"},
                     "ModelTrainer runs the script with its arguments and reports the missing package");
    } else {
        std::println("  skip  ModelTrainer (python3 not found)");
    }

    std::println("{}", ok ? "All ml checks passed." : "ml checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
