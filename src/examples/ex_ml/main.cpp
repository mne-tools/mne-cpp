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
#include <mne/math/interop/eigen.h>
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
using namespace Eigen;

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
    const InferenceTensor probabilities = model->predict(batch); // shape {2, 2}, one row per sample
    const std::string classes = model->metadata("classes");
    //! [onnx_model_usage]
    // NumPy: softmax(x @ W + b) = [[0.6681878, 0.33181223], [0.00235232, 0.9976477]]
    Matrix2f expected;
    expected << 0.6681878f, 0.33181223f, 0.00235232f, 0.9976477f;
    const auto output = probabilities.toFloatMatrix();
    ok &= expect(loaded && model->modelType() == "onnx" && probabilities.shape() == std::vector<int64_t>({2, 2}) && (interop::to_eigen(output.view()) - expected).cwiseAbs().maxCoeff() < 1e-6f && classes == "rest,task",
                 std::format("ONNXModel: p(task) = {:g}, {:g} match NumPy; classes '{}'", output[0, 1], output[1, 1], classes));

    //! [ml_onnx_figure]
    // One batch of rows on the line through the two example tensors, x(s) = (1 - s) row 0 + s row 1, against
    // softmax(x W + b) computed here with the weights of data/make_fixture.py
    constexpr int kRows = 81;
    const auto samples = interop::to_eigen(inputs);
    MatrixXf sweep(kRows, 3);
    std::vector<double> position(kRows);
    for (int i = 0; i < kRows; ++i) {
        position[static_cast<std::size_t>(i)] = -1.0 + 3.0 * i / (kRows - 1);
        const auto s = static_cast<float>(position[static_cast<std::size_t>(i)]);
        sweep.row(i) = (1.0f - s) * samples.row(0) + s * samples.row(1);
    }
    const auto predictions = loaded ? model->predict(InferenceTensor(interop::from_eigen(sweep))).toFloatMatrix() : mne::Matrix<float>();
    const auto predicted = interop::to_eigen(predictions.view());
    Eigen::Matrix<float, 3, 2> weights;
    weights << 1.0f, -1.0f, 0.5f, 0.25f, -2.0f, 2.0f;
    const MatrixXf logits = (sweep * weights).rowwise() + RowVector2f(0.1f, -0.1f);
    MatrixXf reference = (logits.colwise() - logits.rowwise().maxCoeff()).array().exp().matrix();
    const VectorXf sums = reference.rowwise().sum();
    reference = reference.array().colwise() / sums.array();
    const bool sameShape = predicted.rows() == kRows && predicted.cols() == 2;
    const float sweepError = sameShape ? (predicted - reference).cwiseAbs().maxCoeff() : -1.0f;
    ok &= expect(sameShape && sweepError < 1e-6f, std::format("ONNXModel on {} rows matches softmax(x W + b): max error {:g}", kRows, sweepError));
    if (sameShape) {
        const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
        const viz::Font font{"", 0.0, 13.0};
        viz::LineChart chart;
        chart.set_title("affine_softmax.onnx on the line through the two example rows");
        chart.set_x_label("s, input = (1 - s) row 0 + s row 1");
        chart.set_y_label("probability");
        const auto column = [](const auto& m, Index c) {
            std::vector<double> values(static_cast<std::size_t>(m.rows()));
            for (Index r = 0; r < m.rows(); ++r) {
                values[static_cast<std::size_t>(r)] = m(r, c);
            }
            return values;
        };
        chart.add_series(position, column(predicted, 0), "ONNX p(rest)", viz::Color{70, 130, 180});
        chart.add_series(position, column(predicted, 1), "ONNX p(task)", viz::Color{85, 168, 104});
        chart.add_series(position, column(reference, 0), "softmax(x W + b), rest", viz::Color{200, 60, 40}, viz::LineStyle::Dash);
        chart.add_series(position, column(reference, 1), "softmax(x W + b), task", viz::Color{120, 30, 20}, viz::LineStyle::Dash);
        viz::FigureWriter::save(chart.render(900, 460, metrics, font), "onnx_vs_reference",
                                std::format("Class probabilities of the ONNX model (solid) for inputs between and beyond the two example "
                                            "rows (s = 0 and 1) lie on the reference softmax(x W + b) (dashed); max difference {:.2g}.",
                                            sweepError));
    }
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
    const auto bestOutput = best ? best->model->predict(batch).toFloatMatrix() : mne::Matrix<float>();
    const auto bestProbabilities = interop::to_eigen(bestOutput.view());
    const bool onOffered = best && onnx && onnx->is_available(best->choice.device) && best->model->device() == best->choice.device;
    ok &= expect(onOffered && bestProbabilities.rows() == 2 && (bestProbabilities - expected).cwiseAbs().maxCoeff() < 1e-5f,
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
