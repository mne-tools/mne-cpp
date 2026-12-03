//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    MNA library: register operations, build and run a graph, bind parameters and save a project.
 *
 * Two operations are declared in a registry file and given C++ implementations;
 * a three-node graph is validated, executed (also incrementally) with a
 * parameter-tree binding, and stored as .mna (JSON) and .mnx (CBOR) projects.
 * Every result is a closed form. Exits non-zero on any mismatch.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/mna/pipeline_graph.h>
#include <mne/engine/graph_executor.h>
#include <mne/mna/mna_file.h>
#include <mne/engine/operation_registry.h>
#include <mne/engine/operation_schema.h>
#include <mne/mna/parameter_tree.h>
#include <mne/mna/project.h>
#include <mne/engine/registry_loader.h>
#include <mne/mna/project_verification.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/line_chart.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <any>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <numbers>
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

PipelinePort port(std::string name, PortDirection direction)
{
    PipelinePort p;
    p.name = std::move(name);
    p.data_kind = PortDataKind::Matrix;
    p.direction = direction;
    return p;
}

double number(const PortValues& values, std::string_view key)
{
    const auto it = values.find(key);
    return it != values.end() ? std::any_cast<double>(it->second) : 0.0;
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::temp_directory_path(ec) / "ex_mna";
    std::filesystem::create_directories(dir, ec);
    bool ok = !ec;

    const std::filesystem::path registryFile = dir / "ex-registry.json";
    std::ofstream(registryFile) << R"({
  "mna_registry_version": "1.0", "provider": "ex_mna",
  "ops": [
    {"type": "ex_constant", "binding": "internal", "category": "io", "description": "Emit a constant",
     "outputs": [{"name": "out", "kind": "Matrix"}],
     "parameters": [{"name": "value", "type": "double", "required": true}]},
    {"type": "ex_affine", "binding": "internal", "category": "preprocessing", "description": "gain * in + offset",
     "inputs": [{"name": "in", "kind": "Matrix"}], "outputs": [{"name": "out", "kind": "Matrix"}],
     "parameters": [{"name": "gain", "type": "double", "default": 1.0}, {"name": "offset", "type": "double", "default": 0.0}]}
  ]
})";

    //! [mna_registry_loader_usage]
    OperationRegistry& registry = OperationRegistry::instance();
    const int nLoaded = RegistryLoader::load_file(registryFile, registry); // schemas only
    registry.register_op_func("ex_constant", [](const PortValues&, const JSONObject& attrs) -> PortValues {
        return {{"out", attrs["value"].to_double()}};
    });
    registry.register_op_func("ex_affine", [](const PortValues& inputs, const JSONObject& attrs) -> PortValues {
        return {{"out", attrs["gain"].to_double(1.0) * std::any_cast<double>(inputs.at("in")) + attrs["offset"].to_double(0.0)}};
    });
    //! [mna_registry_loader_usage]
    ok &= expect(nLoaded == 2 && registry.has_op("ex_affine") && registry.schema("ex_affine").input_ports.size() == 1 &&
                     registry.missing_ops({"ex_constant", "ex_affine", "ex_unknown"}) == StringList{"ex_unknown"},
                 "RegistryLoader loads 2 ops; missing_ops reports the unknown one");

    //! [mna_graph_build]
    PipelineGraph graph;
    PipelineNode source;
    source.id = "source";
    source.op_type = "ex_constant";
    source.attributes["value"] = 3.0;
    source.outputs.push_back(port("out", PortDirection::Output)); // name, data kind, direction
    graph.add_node(source);

    for (const char* id : {"scale", "shift"}) {
        PipelineNode node;
        node.id = id;
        node.op_type = "ex_affine";
        node.inputs.push_back(port("in", PortDirection::Input));
        node.outputs.push_back(port("out", PortDirection::Output));
        graph.add_node(std::move(node));
    }
    graph.node("scale").attributes["gain"] = 2.0;
    graph.connect("source", "out", "scale", "in");
    graph.connect("scale", "out", "shift", "in");
    //! [mna_graph_build]

    //! [mna_op_schema_validate]
    const StringList problems = registry.schema("ex_affine").validate(graph.node("scale"));
    PipelineNode unset = graph.node("source");
    unset.attributes.clear(); // "value" is required
    const StringList unsetProblems = registry.schema("ex_constant").validate(unset);
    const OperationSchemaPort& affineIn = registry.schema("ex_affine").input_ports.front();       // "in", Matrix, required
    const OperationSchemaAttribute& affineGain = registry.schema("ex_affine").attributes.front(); // "gain", double, default 1
    //! [mna_op_schema_validate]
    ok &= expect(problems.empty() && unsetProblems.size() == 1 && affineIn.name == "in" && affineIn.required && affineGain.name == "gain" &&
                     affineGain.default_value.to_double() == 1.0 && GraphExecutor::validate(graph).empty() &&
                     graph.topological_sort() == StringList{"source", "scale", "shift"},
                 "OperationSchema accepts the wired node and rejects a missing required attribute; graph order source -> scale -> shift");

    //! [mna_param_tree_binding]
    graph.param_tree.set_param("shift/offset", 0.5);
    ParameterBinding binding;
    binding.target_path = "scale/gain";
    binding.expression = "clamp(ref('source::out') * 2, 0, 5)"; // evaluated against node results
    binding.trigger = "on_change";
    graph.param_tree.add_binding(binding);
    //! [mna_param_tree_binding]

    //! [mna_graph_execute]
    GraphExecutor::Context ctx = GraphExecutor::execute(graph);
    const double first = number(ctx.results, "shift::out"); // "nodeId::port"
    const double gainAfterFirst = graph.param_tree.param("scale/gain").to_double();

    graph.node("source").attributes["value"] = 1.0;
    graph.node("source").dirty = true; // only source and its downstream nodes run again
    GraphExecutor::execute_incremental(graph, ctx);
    const double second = number(ctx.results, "shift::out");
    //! [mna_graph_execute]
    // Before execution the binding has no source::out yet, so gain stays 2: 2 * 3 + 0.5 = 6.5.
    // After it, gain = clamp(3 * 2, 0, 5) = 5, so the incremental run gives 5 * 1 + 0.5 = 5.5 and re-binds gain to 2.
    ok &= expect(first == 6.5 && gainAfterFirst == 5.0 && second == 5.5 && graph.param_tree.param("scale/gain").to_double() == 2.0,
                 std::format("GraphExecutor: shift::out = {:g}, then {:g} after the binding sets gain to {:g}", first, second, gainAfterFirst));

    //! [mna_verification_usage]
    ProjectVerification& checks = graph.node("shift").verification;
    checks.explanation = "Adds the offset; the result must stay positive.";
    ProjectVerificationCheck positive;
    positive.id = "out_positive";
    positive.description = "Output is positive";
    positive.phase = "post";         // "pre" sees attributes and inputs, "post" also outputs
    positive.expression = "out > 0"; // or PipelineScript code whose exit code 0 passes
    positive.severity = "error";     // a failed "error" check stops the run
    checks.checks.push_back(positive);
    graph.node("source").attributes["value"] = -2.0;
    graph.node("source").dirty = true;
    GraphExecutor::execute_incremental(graph, ctx);
    const ProjectVerificationResult& verdict = checks.post_results.front();
    const Provenance& provenance = checks.provenance; // versions, host, input SHA-256, timing
    //! [mna_verification_usage]
    // gain is 2 again, so shift::out = 2 * -2 + 0.5 = -3.5 fails the check
    ok &= expect(!verdict.passed && verdict.actual_value == JSONValue(false) && ctx.aborted_node == "shift" && number(ctx.results, "shift::out") == -3.5 &&
                     provenance.mne_cpp_version == MNE_CPP_VERSION && provenance.input_hashes.contains("in"),
                 "ProjectVerification: " + verdict.message);

    //! [mna_project_files]
    ProjectFileRef raw;
    raw.role = ProjectFileRole::Raw;
    raw.path = "sub-01/ses-01/meg/sample_audvis_raw.fif"; // relative POSIX path
    raw.format = "fiff";
    Recording recording;
    recording.id = "run-01";
    recording.files.push_back(raw);
    Session session;
    session.id = "ses-01";
    session.recordings.push_back(recording);
    Subject subject;
    subject.id = "sub-01";
    subject.freesurfer_dir = "subjects/sample";
    subject.sessions.push_back(session);
    PipelineScript report; // a script node: inline code run by an interpreter
    report.language = "python";
    report.code = "print({{in}})";
    //! [mna_project_files]

    //! [mna_project_save]
    Project project;
    project.name = "ex_mna";
    project.subjects.push_back(subject);
    project.pipeline = graph.nodes();
    const std::filesystem::path jsonPath = dir / "pipeline.mna"; // UTF-8 JSON
    const std::filesystem::path cborPath = dir / "pipeline.mnx"; // CBOR with an "MNX1" magic
    const bool saved = project.write(jsonPath) && project.write(cborPath);
    const Expected<Project> fromJson = Project::read(jsonPath); // or why it cannot be read
    const Expected<Project> fromCbor = Project::read(cborPath);
    //! [mna_project_save]
    ok &= expect(saved && fromJson && fromCbor && fromJson->name == "ex_mna" && fromCbor->subjects.size() == 1 &&
                     fromCbor->subjects[0].sessions[0].recordings[0].files[0].path == raw.path &&
                     fromJson->pipeline[2].verification.post_results.front().message == verdict.message && report.language == "python" &&
                     fromJson->pipeline.size() == 3 && fromCbor->pipeline.size() == 3 && fromCbor->pipeline[1].inputs[0].source_node_id == "source" &&
                     fromJson->pipeline[1].attributes["gain"].to_double() == 2.0,
                 "MnaFile round-trips the 3-node pipeline through .mna and .mnx");

    //! [mna_signal_figure]
    // Drive the graph with a signal, one incremental run per sample. The binding sets the gain of the next run from the
    // input of this one, so shift::out(t) = clamp(2 x(t - 1), 0, 5) x(t) + 0.5.
    constexpr int kRuns = 200;
    std::vector<double> run(kRuns);
    std::vector<double> input(kRuns);
    std::vector<double> output(kRuns);
    std::vector<double> expected(kRuns);
    for (int i = 0; i < kRuns; ++i) {
        const double x = 1.5 + 1.5 * std::sin(2.0 * std::numbers::pi * 3.0 * i / kRuns);
        const double gain = i == 0 ? graph.param_tree.param("scale/gain").to_double() : std::clamp(2.0 * input[static_cast<std::size_t>(i - 1)], 0.0, 5.0);
        graph.node("source").attributes["value"] = x;
        graph.node("source").dirty = true;
        GraphExecutor::execute_incremental(graph, ctx);
        const auto k = static_cast<std::size_t>(i);
        run[k] = i;
        input[k] = x;
        output[k] = number(ctx.results, "shift::out");
        expected[k] = gain * x + 0.5;
    }
    double sweepError = 0.0;
    for (int i = 0; i < kRuns; ++i) {
        sweepError = std::max(sweepError, std::fabs(output[static_cast<std::size_t>(i)] - expected[static_cast<std::size_t>(i)]));
    }
    ok &= expect(sweepError < 1e-12, std::format("{} incremental runs follow clamp(2 x(t-1), 0, 5) x(t) + 0.5 (max error {:g})", kRuns, sweepError));

    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    viz::LineChart chart;
    chart.set_title("source -> scale -> shift, one incremental run per sample");
    chart.set_x_label("run");
    chart.set_y_label("value");
    chart.add_series(run, input, "source::out (input)", viz::Color{70, 130, 180});
    chart.add_series(run, output, "shift::out (output)", viz::Color{85, 168, 104});
    chart.add_series(run, expected, "clamp(2 x(t-1), 0, 5) x(t) + 0.5", viz::Color{200, 60, 40}, viz::LineStyle::Dash);
    viz::FigureWriter::save(chart.render(900, 460, metrics, font), "graph_signal",
                            "A sine fed through the executed graph: the output (green) follows the gain the parameter binding sets "
                            "from the previous input, exactly as the closed form (red dashed) predicts.");
    //! [mna_signal_figure]

    std::filesystem::remove_all(dir, ec);
    std::println("{}", ok ? "All mna checks passed." : "mna checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
