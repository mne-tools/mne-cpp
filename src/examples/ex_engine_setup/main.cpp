//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    An engine setup as an MNA document: two sources, a parallel graph, node policies, saved, loaded and run.
 *
 * The setup describes a whole streaming experiment: the sample recording as the reference source and a synthetic
 * EEG stream at 250 Hz as a second source, four band-pass filters with one moving average each on the recording,
 * a low-pass on the second stream, a parameter, the policy of each node (degradation level, budget) and its named
 * outputs. It is saved with a project as .mna, read back by the Engine and run twice: in order on one thread, and
 * on a thread pool, where the four bands run side by side and each filter splits its channels across a team.
 * Both runs give the same evoked responses bit for bit; the example prints how the sources were aligned, what the
 * nodes cost and the speed-up. Exits non-zero on any mismatch. With MNE_CPP_FIGURE_DIR set, the evoked response of
 * the four bands is written there as a figure.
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
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <memory>
#include <print>
#include <set>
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

/** The event codes of the onsets on @p row of a recording. */
std::vector<int> event_codes(const Eigen::MatrixXd& data, Eigen::Index row)
{
    std::set<int> codes;
    for (Eigen::Index t = 1; t < data.cols(); ++t) {
        if (data(row, t - 1) < 0.5 && data(row, t) >= 0.5) {
            codes.insert(static_cast<int>(std::lround(data(row, t))));
        }
    }
    return {codes.begin(), codes.end()};
}

/** Whether two evoked sets hold the same responses bit for bit. */
bool bit_identical(const EvokedSet& a, const EvokedSet& b)
{
    if (a.evoked.size() != b.evoked.size() || a.evoked.empty()) {
        return false;
    }
    for (std::size_t i = 0; i < a.evoked.size(); ++i) {
        const Eigen::MatrixXd& x = a.evoked[i].data;
        const Eigen::MatrixXd& y = b.evoked[i].data;
        if (a.evoked[i].nave != b.evoked[i].nave || x.size() != y.size() ||
            !std::equal(x.data(), x.data() + x.size(), y.data(), [](double u, double v) { return std::bit_cast<std::uint64_t>(u) == std::bit_cast<std::uint64_t>(v); })) {
            return false;
        }
    }
    return true;
}

/** A stream node of a setup: its type, attributes and the node and port it reads from. */
PipelineNode stream_node(std::string id, std::string type, JSONObject attributes, std::string from, bool output = true)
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
    if (output) {
        PipelinePort out;
        out.name = "out";
        out.direction = PortDirection::Output;
        out.data_kind = PortDataKind::RealTimeStream;
        node.outputs.push_back(std::move(out));
    }
    return node;
}

constexpr std::array<std::pair<std::string_view, std::pair<double, double>>, 4> kBands{{{"delta", {1.0, 4.0}},
                                                                                        {"theta", {4.0, 8.0}},
                                                                                        {"alpha", {8.0, 12.0}},
                                                                                        {"beta", {13.0, 30.0}}}};

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser("Saves an engine setup with a project, loads it and runs it in order and on a thread pool.");
    parser.add_option({{"data"}, "MNE-CPP test data <dir>.", "dir", (executable_dir() / ".." / "resources" / "data" / "mne-cpp-test-data").string()});
    if (!parser.parse(argc, argv)) {
        std::println(stderr, "{}", parser.error_text());
        return EXIT_FAILURE;
    }
    const std::string path = (std::filesystem::path(parser.value("data")) / "MEG" / "sample" / "sample_audvis_trunc_raw.fif").string();
    bool ok = true;

    auto raw = read_raw_fif(path);
    if (!raw) {
        std::println(stderr, "Cannot read {}: {}", path, raw.error().what());
        return EXIT_FAILURE;
    }
    Eigen::MatrixXd data;
    Eigen::MatrixXd times;
    ok &= raw->read_raw_segment(data, times);
    const auto trigger = static_cast<int>(std::distance(raw->info.ch_names.begin(), std::ranges::find(raw->info.ch_names, "STI 014")));
    const std::vector<int> codes = event_codes(data, trigger);
    const double sfreq = raw->info.sfreq;

    //! [engine_setup_sources]
    // Two sources: the recording forms the blocks; a synthetic EEG stream at 250 Hz follows it, aligned nominally
    // (samples 0 together). Devices on one clock would declare it: clock_domain, ticks_per_sample, origin_tick.
    EngineSetup setup;
    setup.name = "auditory_bands";
    setup.description = "Evoked responses in four bands of the sample recording, and a second EEG stream low-passed.";
    SetupSource meg;
    meg.id = "meg";
    meg.type = "recording_source";
    meg.attributes = JSONObject{{"path", path}};
    meg.reference = true;
    SetupSource aux;
    aux.id = "aux";
    aux.attributes = JSONObject{{"uri", "synthetic://?eeg=4&stim=0&sfreq=250&realtime=0&duration=60&seed=1"}, {"gating", true}};
    setup.sources = {meg, aux};
    //! [engine_setup_sources]

    //! [engine_setup_document]
    // The graph: four band-pass filters side by side, each into a moving average per event code, and a low-pass on
    // the second stream; a parameter tree entry moves the upper edge of the alpha band
    JSONArray eventCodes;
    for (const int code : codes) {
        eventCodes.push_back(code);
    }
    for (const auto& [band, edges] : kBands) {
        const std::string name(band);
        setup.graph.add_node(stream_node(name, "filter_stream", JSONObject{{"type", "bandpass"}, {"l_freq", edges.first}, {"h_freq", edges.second}}, "meg"));
        setup.graph.add_node(stream_node(name + "_average", "evoked_stream",
                                         JSONObject{{"pre_stim", static_cast<int>(std::lround(0.1 * sfreq))},
                                                    {"post_stim", static_cast<int>(std::lround(0.4 * sfreq))},
                                                    {"trigger_channel", trigger},
                                                    {"averages", 50},
                                                    {"event_codes", eventCodes}},
                                         name, false));
        setup.outputs.push_back(SetupOutput{name, name, "out"});
    }
    setup.graph.add_node(stream_node("aux_filter", "filter_stream", JSONObject{{"type", "lowpass"}, {"h_freq", 30.0}}, "aux"));
    setup.graph.param_tree.set_param("alpha/h_freq", 13.0);
    setup.outputs.push_back(SetupOutput{"aux", "aux_filter", "out"});
    setup.execution.block_size = 64;
    setup.execution.parallel = true;
    //! [engine_setup_document]

    //! [engine_setup_policy]
    // Policies: under overload the beta average goes first, then the second stream is decimated; the delta average
    // is essential and never degraded; every filter has a budget of a block period, reported when it overruns
    setup.policies.insert("beta_average", node_policy_to_json(NodePolicy{.degradation_level = 1}));
    NodePolicy decimated;
    decimated.degradation_level = 2;
    decimated.overload = OverloadAction::Decimate;
    decimated.decimation = 4;
    setup.policies.insert("aux_filter", node_policy_to_json(decimated));
    NodePolicy essential;
    essential.essential = true;
    setup.policies.insert("delta_average", node_policy_to_json(essential));
    NodePolicy budgeted;
    budgeted.budget = std::chrono::nanoseconds(std::llround(64.0 / sfreq * 1e9));
    for (const auto& [band, edges] : kBands) {
        setup.policies.insert(band, node_policy_to_json(budgeted));
    }
    setup.execution.block_budget_us = 64.0 / sfreq * 1e6;
    //! [engine_setup_policy]

    // Saved with a project, next to its pipeline, and read back: the document is all the engine needs
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::temp_directory_path(ec) / "ex_engine_setup";
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path file = dir / "experiment.mna";
    Project project;
    project.name = "Engine setups";
    EngineSetup sequential = setup;
    sequential.name = "auditory_bands_sequential";
    sequential.execution.parallel = false;
    project.setups = {setup, sequential};
    const auto written = project.write(file);
    const auto readBack = Project::read(file);
    ok &= expect(written && readBack && readBack->setups.size() == 2 && readBack->to_json() == project.to_json(),
                 std::format("The project with two setups round-trips through {} ({} bytes)", file.filename().string(),
                             std::filesystem::file_size(file, ec)));

    //! [engine_setup_run]
    // The Engine compiles a setup from the file and runs it; the parallel one on the process-wide thread pool
    Engine engine;
    std::vector<std::shared_ptr<EvokedStream>> averages;
    std::array<double, 2> seconds{0.0, 0.0};
    std::shared_ptr<CompiledGraph> parallel;
    for (const std::string& name : {sequential.name, setup.name}) {
        auto compiled = engine.load_setup(file, name);
        if (!compiled) {
            std::println(stderr, "{}", compiled.error().message);
            return EXIT_FAILURE;
        }
        const auto start = std::chrono::steady_clock::now();
        const auto stats = compiled->run();
        const bool isParallel = name == setup.name;
        seconds[isParallel ? 1 : 0] = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        const SourceStats second = compiled->graph->source_stats("aux");
        ok &= expect(stats && stats->samples == static_cast<std::uint64_t>(data.cols()) && stats->errors == 0 && second.samples > 0,
                     std::format("{}: {} blocks on {} lane(s), filters in teams of {}; the 250 Hz stream delivered {} samples ({} aligned)", name,
                                 stats ? stats->blocks : 0, compiled->graph->lanes(), compiled->graph->team("alpha"), second.samples,
                                 second.exact ? "exactly" : "nominally"));
        averages.push_back(compiled->graph->node_as<EvokedStream>("alpha_average"));
        if (isParallel) {
            parallel = compiled->graph;
        }
    }
    // What each filter cost on the pool, and what the executor reported (overruns, degradation, hangs)
    for (const auto& [band, edges] : kBands) {
        const NodeStats stats = parallel->node_stats(band);
        std::println("        {:<6} {:>4} blocks, {:6.1f} us per block on average, longest {:6.1f} us, {} overruns, {}", band, stats.calls,
                     stats.calls > 0 ? static_cast<double>(stats.total.count()) / 1000.0 / static_cast<double>(stats.calls) : 0.0,
                     static_cast<double>(stats.longest.count()) / 1000.0, stats.overruns, to_string(stats.state));
    }
    const std::vector<ExecutionEvent> events = parallel->take_events();
    //! [engine_setup_run]
    std::println("        {} execution events (overruns, degradation, hangs)", events.size());
    ok &= expect(averages.size() == 2 && averages[0] && averages[1] && bit_identical(averages[0]->evoked(), averages[1]->evoked()),
                 std::format("The parallel run gives the evoked responses of the sequential one bit for bit; {:.1f} ms against {:.1f} ms",
                             1000.0 * seconds[1], 1000.0 * seconds[0]));
    ok &= expect(parallel->attributes("alpha")["h_freq"].to_double() == 13.0 && parallel->policy("delta_average").essential,
                 "The parameter tree and the node policies of the document are in the compiled graph");

    // The figure: the evoked response of the first event code in each band, at the EEG channel with the largest one
    if (!parallel) {
        return EXIT_FAILURE;
    }
    Eigen::Index channel = 0;
    double largest = 0.0;
    const Evoked& alpha = parallel->node_as<EvokedStream>("alpha_average")->evoked().evoked.front();
    for (Eigen::Index row = 0; row < alpha.data.rows(); ++row) {
        if (raw->info.chs[static_cast<std::size_t>(row)].kind == FIFFV_EEG_CH && alpha.data.row(row).cwiseAbs().maxCoeff() > largest) {
            largest = alpha.data.row(row).cwiseAbs().maxCoeff();
            channel = row;
        }
    }
    const bool nano = largest < 1e-6;
    const double scale = nano ? 1e9 : 1e6;
    viz::LineChart chart;
    chart.set_title(std::format("Evoked response of event {} at {} in four bands, run from a setup document on a thread pool", alpha.comment,
                                raw->info.ch_names[static_cast<std::size_t>(channel)]));
    chart.set_x_label("time relative to the onset (ms)");
    chart.set_y_label(nano ? "nV" : "µV");
    const std::array<viz::Color, 4> colors{viz::Color{70, 130, 180}, viz::Color{60, 160, 90}, viz::Color{200, 60, 40}, viz::Color{150, 90, 170}};
    for (std::size_t b = 0; b < kBands.size(); ++b) {
        const Evoked& evoked = parallel->node_as<EvokedStream>(std::string(kBands[b].first) + "_average")->evoked().evoked.front();
        std::vector<double> ms(static_cast<std::size_t>(evoked.times.size()));
        std::vector<double> trace(ms.size());
        for (std::size_t i = 0; i < ms.size(); ++i) {
            ms[i] = 1000.0 * evoked.times(static_cast<Eigen::Index>(i));
            trace[i] = scale * evoked.data(channel, static_cast<Eigen::Index>(i));
        }
        chart.add_series(ms, trace, std::format("{} {}-{} Hz", kBands[b].first, kBands[b].second.first, kBands[b].second.second), colors[b]);
    }
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    viz::FigureWriter::save(chart.render(900, 460, metrics, viz::Font{"", 0.0, 13.0}), "setup_bands",
                            "One setup document, two sources, four bands: the engine ran the bands side by side and split each filter's "
                            "channels across a team, with the evoked responses of the sequential run bit for bit.");

    std::filesystem::remove_all(dir, ec);
    std::println("{}", ok ? "All engine setup checks passed." : "engine setup checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
