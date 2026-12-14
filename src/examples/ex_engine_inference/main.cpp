//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    A stateful ONNX model as an engine node: tensors bound once, state carried from block to block.
 *
 * A recurrent model (a running sum per channel whose state is its last output, written by
 * src/tests/test_engine_inference_stream/data/make_stateful_integrator.py) runs block by block in a compiled graph
 * through the inference_stream node: prepare() binds the model's inputs and outputs to buffers through an ONNX
 * Runtime IoBinding, times each candidate placement (operator threads) and keeps the fastest; process() copies the
 * block in, runs the model and copies the state output into the state input. Streamed, the model gives what the
 * cumulative sum of the whole recording gives. Exits non-zero on a mismatch; without ONNX Runtime it says so and
 * exits successfully. With MNE_CPP_FIGURE_DIR set, the input and the model's output are written there as a figure.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/engine/engine.h>
#include <mne/ml/ml.h>
#include <mne/viz/viz.h>
#ifdef MNE_USE_ONNXRUNTIME
#include <mne/ml/backends/onnx/ml_onnx.h>
#endif

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <format>
#include <memory>
#include <print>
#include <string_view>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

#ifdef MNE_USE_ONNXRUNTIME
namespace
{

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

} // namespace
#endif

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
#ifndef MNE_USE_ONNXRUNTIME
    std::println("ONNX Runtime is not built (mne_ml_onnx); nothing to run.");
    return EXIT_SUCCESS;
#else
    constexpr double kSfreq = 250.0;
    constexpr Eigen::Index kChannels = 4;
    constexpr Eigen::Index kSamples = 2000;
    constexpr Eigen::Index kBlock = 25;
    bool ok = true;

    Eigen::MatrixXd recording(kChannels, kSamples);
    for (Eigen::Index t = 0; t < kSamples; ++t) {
        for (Eigen::Index c = 0; c < kChannels; ++c) {
            recording(c, t) = std::sin(2.0 * 3.0 * static_cast<double>(c + 1) * static_cast<double>(t) / kSfreq) - 0.02 * static_cast<double>(c);
        }
    }

    //! [engine_inference_usage]
    // The ONNX backend registers once; the node loads the model by path and links its state output to its state input
    register_onnx_backend();
    auto node = NodeRegistry::instance().create("inference_stream", JSONObject{{"model", MNE_EX_INFERENCE_DATA_DIR "/stateful_integrator_f64.onnx"}, {"input", "x"}, {"output", "y"}, {"states", JSONArray{JSONValue(JSONArray{"state_out", "state"})}}, {"threads", JSONArray{1, 2}}});
    if (!node) {
        std::println("inference_stream: {}", node.error().message);
        return EXIT_FAILURE;
    }
    NodeGraph graph;
    graph.add("source", std::make_shared<RecordingSource>(recording, nullptr, kSfreq)).add("model", *node).connect("source", "model");
    CompileOptions options;
    options.block_size = kBlock;
    auto compiled = CompiledGraph::compile(graph, options); // prepare(): binds the tensors, measures the placements
    if (!compiled) {
        std::println("compile: {}", compiled.error().message);
        return EXIT_FAILURE;
    }
    Eigen::MatrixXd streamed(kChannels, kSamples);
    Eigen::Index done = 0;
    while ((*compiled)->acquire(0ns) && (*compiled)->process()) {
        const BlockView out = (*compiled)->output("model");
        streamed.middleCols(done, out.samples()) = out.data();
        done += out.samples();
    }
    //! [engine_inference_usage]

    Eigen::MatrixXd reference(kChannels, kSamples);
    for (Eigen::Index c = 0; c < kChannels; ++c) {
        double sum = 0.0;
        for (Eigen::Index t = 0; t < kSamples; ++t) {
            sum += recording(c, t);
            reference(c, t) = sum;
        }
    }
    const double error = done == kSamples ? (streamed - reference).cwiseAbs().maxCoeff() / reference.cwiseAbs().maxCoeff() : 1.0;
    ok &= expect(error < 1e-12, std::format("{} blocks of {} through the ONNX model equal the cumulative sum of the recording (relative error {:.1e})", kSamples / kBlock, kBlock, error));
    const auto model = (*compiled)->node_as<InferenceStream>("model");
    const auto& latencies = model->candidate_latencies();
    ok &= expect(latencies.size() == 2, std::format("placement by measured latency: median run {:.1f} us on 1 thread, {:.1f} us on 2; kept {}", latencies.empty() ? 0.0 : 1e-3 * static_cast<double>(latencies.front().count()), latencies.size() < 2 ? 0.0 : 1e-3 * static_cast<double>(latencies.back().count()), model->placement().threads));
    std::println("  ONNX Runtime allocates inside Run, so the node reports allocation_free = {}", model->spec().allocation_free);

    // The figure: the first channel and the model's running sum of it, against the reference
    std::vector<double> seconds(static_cast<std::size_t>(kSamples));
    std::vector<double> input(seconds.size());
    std::vector<double> output(seconds.size());
    std::vector<double> expected(seconds.size());
    for (std::size_t i = 0; i < seconds.size(); ++i) {
        const auto t = static_cast<Eigen::Index>(i);
        seconds[i] = static_cast<double>(t) / kSfreq;
        input[i] = 10.0 * recording(0, t);
        output[i] = streamed(0, t);
        expected[i] = reference(0, t);
    }
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    viz::LineChart chart;
    chart.set_title(std::format("Stateful ONNX model in the engine, blocks of {} samples", kBlock));
    chart.set_x_label("time (s)");
    chart.set_y_label("value");
    chart.add_series(seconds, input, "input, channel 1 (x 10)", viz::Color{150, 150, 150});
    chart.add_series(seconds, output, "model output: running sum carried across blocks", viz::Color{70, 130, 180});
    chart.add_series(seconds, expected, "cumulative sum of the whole recording", viz::Color{200, 60, 40}, viz::LineStyle::Dash);
    viz::FigureWriter::save(chart.render(900, 460, metrics, font), "stateful_model_stream",
                            std::format("A recurrent ONNX model run block by block (blue) continues across block boundaries through its "
                                        "state tensors and equals the whole-recording result (red dashed) within {:.0e}.",
                                        std::max(error, 1e-16)));

    std::println("{}", ok ? "All inference checks passed." : "inference checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
#endif
}
