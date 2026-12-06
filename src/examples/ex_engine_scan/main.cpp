//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The processing of MNE Scan as engine nodes: noise reduction, averaging, covariance, a dSPM operator that
 *           follows them, head position, a forward solution that follows the head and connectivity.
 *
 * Two engine setups run the nodes that replace the processing plugins of MNE Scan 2.x. The first,
 * resources/examples/scan/inverse_dspm.mna, is the 2.x dSPM pipeline recreated as a setup: the sample recording passes
 * SSP and a 1-40 Hz band pass (noise_reduction_stream), a running noise covariance (covariance_stream) and averages
 * (evoked_stream) are published, and a dSPM operator (source_estimate_stream) follows the covariance it observes
 * (covariance_from) and localizes every new average of event 1 it observes (evoked_from). The second setup, built here,
 * tracks the head of the HPI recording (head_position_stream), recomputes the forward solution on a side thread when
 * the head moved (forward_stream, head_position_from) and estimates the coherence of the gradiometers
 * (connectivity_stream). A parameter of each setup is changed while it runs. Exits non-zero when a node publishes
 * nothing. With MNE_CPP_FIGURE_DIR set, the filtered trace, the dSPM estimate of the average and the head movement
 * are written there as figures.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/engine/engine.h>
#include <mne/io/io.h>
#include <mne/mna/mna.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <functional>
#include <memory>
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

/** Replaces ${TEST_DATA} at the start of every text attribute of the setup's sources and nodes by @p data. */
void resolve_paths(EngineSetup& setup, const std::string& data)
{
    constexpr std::string_view kVariable = "${TEST_DATA}";
    const auto resolve = [&data, kVariable](JSONObject& attributes) {
        for (const std::string& key : attributes.keys()) {
            const std::string text = attributes[key].to_std_string();
            if (attributes[key].is_string() && text.starts_with(kVariable)) {
                attributes.insert(key, data + text.substr(kVariable.size()));
            }
        }
    };
    for (SetupSource& source : setup.sources) {
        resolve(source.attributes);
    }
    for (const PipelineNode& node : setup.graph.nodes()) {
        resolve(setup.graph.node(node.id).attributes);
    }
}

/** A stream node of a setup reading the output "out" of @p from. */
PipelineNode stream_node(std::string id, std::string type, JSONObject attributes, std::string from)
{
    PipelineNode node;
    node.id = std::move(id);
    node.op_type = std::move(type);
    node.attributes = std::move(attributes);
    node.exec_mode = ExecutionMode::Stream;
    PipelinePort input;
    input.name = "in";
    input.data_kind = PortDataKind::RealTimeStream;
    input.source_node_id = std::move(from);
    input.source_port_name = "out";
    node.inputs.push_back(std::move(input));
    return node;
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser("Runs the processing of MNE Scan as engine nodes: the dSPM setup of resources/examples/scan and a head-tracking setup.");
    parser.add_option({{"data"}, "MNE-CPP test data <dir>.", "dir", (executable_dir() / ".." / "resources" / "data" / "mne-cpp-test-data").string()});
    parser.add_option({{"setup"}, "The dSPM setup <file>.", "file", resource_path("examples/scan/inverse_dspm.mna").string()});
    if (!parser.parse(argc, argv)) {
        std::println(stderr, "{}", parser.error_text());
        return EXIT_FAILURE;
    }
    const std::string data = parser.value("data");
    std::filesystem::path file = parser.value("setup");
    if (std::error_code ec; !std::filesystem::exists(file, ec)) {
        file = std::filesystem::path(EX_ENGINE_SCAN_SETUP);
    }
    bool ok = true;
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};

    // ---------------------------------------------------------------------------------------------------------
    //! [noise_reduction_usage]
    // A node by its registered type and the attributes a setup gives it: SSP and the 2.x default band pass
    auto raw = read_raw_fif(data + "/MEG/sample/sample_audvis_trunc_raw.fif");
    if (!raw) {
        std::println(stderr, "Cannot read the sample recording: {}", raw.error().what());
        return EXIT_FAILURE;
    }
    const auto info = std::make_shared<Info>(raw->info);
    Eigen::MatrixXd samples;
    Eigen::MatrixXd times;
    ok &= raw->read_raw_segment(samples, times, raw->first_samp, raw->first_samp + 1199);
    auto created = NodeRegistry::instance().create("noise_reduction_stream", JSONObject{{"ssp", true}, {"filter", true}, {"l_freq", 1.0}, {"h_freq", 40.0}});
    auto clean = std::dynamic_pointer_cast<NoiseReductionStream>(*created);
    const std::array signal{SignalInfo{.channels = info->nchan, .sfreq = info->sfreq, .info = info, .geometry = {}}};
    ok &= clean->prepare(signal, 100).has_value();
    Eigen::MatrixXd cleaned(samples.rows(), samples.cols());
    for (Eigen::Index start = 0; start < samples.cols(); start += 100) {
        const auto in = samples.middleCols(start, 100);
        auto out = cleaned.middleCols(start, 100);
        const std::array inputs{BlockView(in.data(), in.rows(), 100, static_cast<std::uint64_t>(start), info->sfreq)};
        const std::array outputs{BlockWriteView(out.data(), out.rows(), 100, static_cast<std::uint64_t>(start), info->sfreq)};
        ok &= clean->process(inputs, outputs).has_value(); // allocates nothing
    }
    //! [noise_reduction_usage]
    const auto eeg = static_cast<Eigen::Index>(index_of(info->ch_names, "EEG 001"));
    const Eigen::Index delay = 64; // half the order of 128: the filtered channels lag by the FIR's group delay
    // The band pass removes what changes from sample to sample faster than 40 Hz
    const auto roughness = [](const Eigen::RowVectorXd& trace) {
        return (trace.tail(trace.size() - 1) - trace.head(trace.size() - 1)).norm() / std::sqrt(static_cast<double>(trace.size() - 1));
    };
    const double before = roughness(samples.row(eeg).segment(600, 400));
    const double after = roughness(cleaned.row(eeg).segment(600 + delay, 400));
    ok &= expect(after < 0.5 * before, std::format("noise_reduction_stream smooths EEG 001: sample-to-sample change {:.3g} uV -> {:.3g} uV", 1e6 * before, 1e6 * after));
    {
        std::vector<double> ms;
        std::vector<double> recorded;
        std::vector<double> denoised;
        const double mean = samples.row(eeg).mean();
        for (Eigen::Index t = 600; t + delay < samples.cols(); ++t) {
            ms.push_back(1000.0 * static_cast<double>(t) / info->sfreq);
            recorded.push_back(1e6 * (samples(eeg, t) - mean));
            denoised.push_back(1e6 * cleaned(eeg, t + delay));
        }
        viz::LineChart chart;
        chart.set_title("noise_reduction_stream: EEG 001, SSP and the causal 1-40 Hz band pass of MNE Scan 2.x");
        chart.set_x_label("time (ms)");
        chart.set_y_label("µV");
        chart.add_series(ms, recorded, "recorded (offset removed)", viz::Color{170, 170, 170});
        chart.add_series(ms, denoised, "noise_reduction_stream, aligned by its group delay", viz::Color{1, 76, 163});
        viz::FigureWriter::save(chart.render(900, 420, metrics, font), "noise_reduction",
                                "EEG 001 of the sample recording before and after noise_reduction_stream: the SSP projectors and the causal 1-40 Hz "
                                "FIR band pass MNE Scan 2.x applied, block by block; the filtered trace is shifted back by the filter's group delay.");
    }

    // ---------------------------------------------------------------------------------------------------------
    Engine engine;
    {
        // The setup and its nodes are released before the second one runs
        //! [inverse_setup_usage]
        // The dSPM setup: paths relative to the test data, a live parameter, run offline to the end of the recording
        auto project = MnaFile::read(file);
        if (!project || project->setups.empty()) {
            std::println(stderr, "Cannot read the setup {}", file.string());
            return EXIT_FAILURE;
        }
        EngineSetup dspm = project->setups.front();
        resolve_paths(dspm, data);
        auto compiled = engine.load_setup(dspm);
        if (!compiled) {
            std::println(stderr, "{}", compiled.error().message);
            return EXIT_FAILURE;
        }
        const std::shared_ptr<CompiledGraph>& graph = compiled->graph;
        ok &= graph->set_parameter("clean", "h_freq", 35.0).has_value(); // committed at the first block boundary
        const auto stats = compiled->run();
        auto inverse = graph->node_as<SourceEstimateStream>("inv");
        ok &= inverse->wait_until_idle(std::chrono::minutes(2));
        SourceEstimateStream::Published estimate;
        const std::uint64_t estimates = inverse->latest(estimate, "evoked_estimate");
        //! [inverse_setup_usage]
        const auto summary = *graph->node("cov")->result_summary("covariance");
        ok &= expect(stats && stats->errors == 0 && summary["version"].to_integer() > 0,
                     std::format("{}: {} blocks; {} covariances published, the last of {} degrees of freedom", dspm.name, stats ? stats->blocks : 0,
                                 summary["version"].to_integer(), summary["nfree"].to_integer()));
        ok &= expect(estimates > 0 && estimate.values.size() > 0,
                     std::format("source_estimate_stream localized {} averages of event 1 with the operator of the newest covariance; the last of {} "
                                 "epochs, {} sources",
                                 estimates, estimate.nave, estimate.values.size()));
        ok &= expect(graph->attributes("clean")["h_freq"].to_double() == 35.0, "the live h_freq of the noise reduction is in the setup's attributes");
        if (estimates > 0) {
            std::vector<double> sorted(estimate.values.data(), estimate.values.data() + estimate.values.size());
            std::ranges::sort(sorted, std::greater<>());
            std::vector<double> rank(sorted.size());
            for (std::size_t i = 0; i < rank.size(); ++i) {
                rank[i] = static_cast<double>(i + 1);
            }
            viz::LineChart chart;
            chart.set_title("source_estimate_stream: dSPM of the average of event 1, 100 ms after the onset");
            chart.set_x_label("source, by decreasing dSPM value");
            chart.set_y_label("dSPM");
            chart.add_series(rank, sorted, std::format("{} epochs averaged by evoked_stream", estimate.nave), viz::Color{1, 76, 163});
            viz::FigureWriter::save(chart.render(900, 420, metrics, font), "dspm_average",
                                    std::format("The dSPM values of the {} sources 100 ms after the onset of event 1, the average of {} epochs, from an "
                                                "operator that followed the running noise covariance; the largest is {:.1f}.",
                                                estimate.values.size(), estimate.nave, sorted.front()));
        }
    }

    // ---------------------------------------------------------------------------------------------------------
    //! [forward_stream_usage]
    // Head tracking: the forward solution follows the head position the HPI node publishes, on a side thread
    EngineSetup tracking;
    tracking.name = "head_tracking";
    SetupSource hpiRecording;
    hpiRecording.id = "meg";
    hpiRecording.type = "recording_source";
    hpiRecording.attributes = JSONObject{{"path", data + "/MEG/sample/test_hpiFit_raw.fif"}};
    hpiRecording.reference = true;
    tracking.sources = {hpiRecording};
    JSONObject coils{{"window", 300}, {"hop", 150}, {"max_error", 10.0}, {"movement_threshold", 3.0}};
    coils.insert("coil_frequencies", JSONArray{166, 154, 161, 158});
    // Offline the recording is read faster than the coils are fitted: fit on the engine's thread, every window
    coils.insert("asynchronous", false);
    tracking.graph.add_node(stream_node("hpi", "head_position_stream", coils, "meg"));
    tracking.graph.add_node(stream_node("fwd", "forward_stream",
                                        JSONObject{{"bem", data + "/subjects/sample/bem/sample-5120-bem.fif"},
                                                   {"src", data + "/subjects/sample/bem/sample-oct-6-src.fif"},
                                                   {"mri_head", data + "/MEG/sample/all-trans.fif"},
                                                   {"meas", data + "/MEG/sample/test_hpiFit_raw.fif"},
                                                   {"include_eeg", false},
                                                   {"movement_threshold", 2.0},
                                                   {"head_position_from", "hpi"}},
                                        "meg"));
    tracking.graph.add_node(stream_node("coh", "connectivity_stream", JSONObject{{"metric", "COR"}, {"trials", 5}, {"channels", "grad"}}, "meg"));
    tracking.execution.block_size = 200;
    auto headTracking = engine.load_setup(tracking);
    if (!headTracking) {
        std::println(stderr, "{}", headTracking.error().message);
        return EXIT_FAILURE;
    }
    ok &= headTracking->graph->set_parameter("coh", "metric", std::string("COH")).has_value();
    const auto tracked = headTracking->run();
    auto positions = headTracking->graph->node_as<HeadPositionStream>("hpi");
    auto forward = headTracking->graph->node_as<ForwardStream>("fwd");
    ok &= forward->wait_until_idle(std::chrono::minutes(5));
    //! [forward_stream_usage]
    HeadPositionStream::Published position;
    const std::uint64_t accepted = positions->latest(position);
    const std::vector<HeadPositionFit> fits = positions->take_fits();
    const auto solution = *forward->result_summary("forward");
    ok &= expect(tracked && tracked->errors == 0 && accepted > 0 && solution["computation"].to_integer() >= 2,
                 std::format("head_tracking: {} head positions accepted, the last {:.1f} mm from the reference; forward_stream computed its solution of "
                             "{} sources {} times as the head moved",
                             accepted, 1000.0 * position.movement, solution["nsource"].to_integer(), solution["computation"].to_integer()));
    auto connectivity = headTracking->graph->node_as<ConnectivityStream>("coh");
    ok &= connectivity->wait_for_trials(std::chrono::minutes(1));
    const auto network = *connectivity->result_summary("network");
    ok &= expect(network["version"].to_integer() > 0 && network["metric"].to_std_string() == "COH",
                 std::format("connectivity_stream published {} coherence networks of {} gradiometers", network["version"].to_integer(), network["nodes"].to_integer()));
    std::vector<double> seconds;
    std::vector<double> movement;
    std::vector<double> rotation;
    for (const HeadPositionFit& fit : fits) {
        if (fit.accepted) {
            seconds.push_back(static_cast<double>(fit.end_sample) / positions->prepared_inputs().front().sfreq);
            movement.push_back(1000.0 * fit.fit.fHeadMovementDistance);
            rotation.push_back(fit.fit.fHeadMovementAngle);
        }
    }
    if (!seconds.empty()) {
        viz::LineChart chart;
        chart.set_title("head_position_stream: movement since the reference position");
        chart.set_x_label("end of the fitted window (s)");
        chart.set_y_label("mm, degrees");
        chart.add_series(seconds, movement, "movement (mm)", viz::Color{1, 76, 163});
        chart.add_series(seconds, rotation, "rotation (degrees)", viz::Color{141, 198, 63});
        viz::FigureWriter::save(chart.render(900, 420, metrics, font), "head_movement",
                                std::format("Movement and rotation of the head since the reference position, of {} accepted fits; a fit that moved more "
                                            "than 3 mm or 5 degrees becomes the new reference. forward_stream computed its solution {} time(s).",
                                            movement.size(), solution["computation"].to_integer()));
    }

    std::println("{}", ok ? "All MNE Scan node checks passed." : "MNE Scan node checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
