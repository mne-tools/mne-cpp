//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The live engine: parameters changed while a graph runs, a view fed without blocking, results read on any
 *           thread, and the command registry that publishes all of it.
 *
 * The sample recording is replayed in real time (ten times faster than recorded, so the example stays short) through
 * a causal band-pass filter into a moving average per event code and into a DisplayOutput. While the graph runs:
 *
 * - a view thread reads the decimated EEG trace from the DisplayOutput's lock-free ring;
 * - the main thread reads the evoked responses the averaging node publishes into its latest-value slot;
 * - the filter's upper cut-off is lowered through the CommandRegistry, as a palette, the control channel or an agent
 *   would do it ("pipeline/filter/h_freq"): staged on this thread, committed by the real-time thread at a block
 *   boundary, reported with the sample it took effect at;
 * - the number of averages changes at a block boundary, keeping the newest epochs, and the epoch length by a rebuilt
 *   graph swapped in between two blocks without losing a sample.
 *
 * The registry also holds an application command, the operations of the OperationRegistry and the controls of a
 * synthetic amplifier; --registry-json writes it as JSON, which CI validates (scripts/validate_command_registry.py).
 * Finally a volume stream shows the geometry a stream carries into the engine (D38), and the parts of the acquisition
 * service (mne_scan --headless): a display ring in named shared memory read through its name, the registry served over
 * the control channel to an agent that observes until it is granted to act, and a RecordingOutput that records to
 * FIFF with an annotation. Exits non-zero on any mismatch.
 * With MNE_CPP_FIGURE_DIR set, the trace the view received is written there as a figure, before and after the change.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/acq.h>
#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/engine/engine.h>
#include <mne/io/io.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <print>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <type_traits>
#include <variant>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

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

/** A parameter value as text, e.g. "8" or "bandpass". */
std::string value_text(const NodeParameterValue& value)
{
    return std::visit(
        [](const auto& v) -> std::string {
            using V = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<V, std::monostate>) {
                return "-";
            } else if constexpr (std::is_same_v<V, std::vector<double>>) {
                std::string text;
                for (const double item : v) {
                    text += (text.empty() ? "" : ", ") + std::format("{}", item);
                }
                return "[" + text + "]";
            } else {
                return std::format("{}", v);
            }
        },
        value);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser("Changes parameters of a running graph, feeds a view and publishes everything in a command registry.");
    parser.add_option({{"data"}, "MNE-CPP test data <dir>.", "dir", (executable_dir() / ".." / "resources" / "data" / "mne-cpp-test-data").string()});
    parser.add_option({{"speed"}, "Pace of the real-time replay relative to the recording.", "factor", "10"});
    parser.add_option({{"registry-json"}, "Write the command registry as JSON to <file>.", "file", ""});
    if (!parser.parse(argc, argv)) {
        std::println(stderr, "{}", parser.error_text());
        return EXIT_FAILURE;
    }
    const std::string path = (std::filesystem::path(parser.value("data")) / "MEG" / "sample" / "sample_audvis_trunc_raw.fif").string();
    bool ok = true;

    // The event codes, the stimulus channel and an EEG channel of the recording
    auto raw = read_raw_fif(path);
    if (!raw) {
        std::println(stderr, "Cannot read {}: {}", path, raw.error().what());
        return EXIT_FAILURE;
    }
    Eigen::MatrixXd data;
    Eigen::MatrixXd times;
    ok &= raw->read_raw_segment(data, times);
    const auto trigger = static_cast<int>(std::distance(raw->info.ch_names.begin(), std::ranges::find(raw->info.ch_names, "STI 014")));
    const auto eeg = static_cast<int>(std::distance(raw->info.chs.begin(), std::ranges::find(raw->info.chs, FIFFV_EEG_CH, &ChannelInfo::kind)));
    const std::vector<int> codes = event_codes(data, trigger);
    const double sfreq = raw->info.sfreq;
    std::println("{}: {} channels, {} samples at {:.1f} Hz, {} event codes", path, raw->info.chs.size(), data.cols(), sfreq, codes.size());

    //! [engine_live_display]
    // The view's tap: every 4th sample of the EEG channel and the stimulus channel, 10 s in a lock-free ring
    auto display = std::make_shared<DisplayOutput>(DisplayOutput::Settings{.decimation = 4, .picks = {eeg, trigger}, .seconds = 10.0, .name = "eeg", .memory = nullptr});
    //! [engine_live_display]

    //! [engine_live_parameters]
    // replay -> band-pass 1-40 Hz -> moving average of the newest 20 epochs per event code, and -> a view
    auto replay = StreamSource::open(std::format("fiff://{}?realtime=1&speed={}", path, parser.value("speed")));
    if (!replay) {
        std::println(stderr, "{}", replay.error().message);
        return EXIT_FAILURE;
    }
    auto filter = std::make_shared<FilterStream>(FilterStream::Settings{.type = IIRFilter::BandPass, .order = 4, .l_freq = 1.0, .h_freq = 40.0, .picks = {}});
    EvokedStream::Settings epochs;
    epochs.pre_stim = static_cast<int>(std::lround(0.1 * sfreq));
    epochs.post_stim = static_cast<int>(std::lround(0.3 * sfreq));
    epochs.trigger_channel = trigger;
    epochs.averages = 20;
    epochs.baseline = std::pair(-0.1f, 0.0f);
    epochs.event_codes = codes;
    auto average = std::make_shared<EvokedStream>(epochs);
    NodeGraph graph;
    graph.add("source", *replay).add("filter", filter).add("average", average).add("display", display);
    graph.connect("source", "filter").connect("filter", "average").connect("filter", "display");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 64});
    if (!compiled) {
        std::println(stderr, "{}", compiled.error().message);
        return EXIT_FAILURE;
    }
    for (const NodeParameterInfo& info : filter->parameters()) {
        std::println("  filter/{} ({}, {}, {}): {}", info.id, to_string(info.type), info.unit.empty() ? std::string("-") : info.unit, to_string(info.apply),
                     value_text(*filter->parameter(info.id)));
    }
    //! [engine_live_parameters]

    //! [engine_live_registry]
    // One registry: an application command, the operations, the controls of a device, the parameters of the graph
    auto executor = std::make_shared<BlockExecutor>(*compiled);
    CommandRegistry registry;
    std::atomic<std::uint64_t> changes{0};
    registry.subscribe([&changes](std::uint64_t /*version*/) { changes.fetch_add(1); });
    CommandEntry stop;
    stop.id = "scan.stop";
    stop.label = "Stop";
    stop.group = "Acquisition";
    stop.menu_path = "Acquisition/Stop";
    stop.default_shortcut = "Ctrl+.";
    stop.description = "Stops the running graph after the current block.";
    stop.kind = CommandKind::Instant;
    stop.effects = EffectAcquire;
    stop.source = "application";
    stop.examples.emplace_back();
    stop.enabled = [executor]() {
        return executor->running();
    };
    stop.handler = [executor](const JSONObject& /*params*/) -> CommandOutcome {
        executor->stop();
        return JSONValue(JSONObject{{"stopped", true}});
    };
    ok &= expect(registry.add(std::move(stop)).has_value(), "Application command scan.stop added");
    Engine engine;
    const auto operations = add_operations(registry, OperationRegistry::instance(), engine);
    auto amplifier = AcquisitionDevice::open("synthetic://?eeg=4&meg=0&realtime=false&duration=1");
    std::shared_ptr<AcquisitionDevice> device = amplifier ? std::make_shared<AcquisitionDevice>(std::move(*amplifier)) : nullptr;
    const auto controls = add_device_controls(registry, "amp", device);
    const auto parameters = add_node_parameters(registry, executor);
    ok &= expect(operations && controls && parameters && changes.load() == 4,
                 std::format("Registry: {} operations, {} device controls, {} node parameters and results; {} notifications, version {}",
                             operations.value_or(0), controls.value_or(0), parameters.value_or(0), changes.load(), registry.version()));
    const CommandOutcome gain = registry.invoke("devices/amp/gain", JSONObject{{"value", 2.0}});
    ok &= expect(gain && gain->to_object()["value"].to_double() == 2.0, "devices/amp/gain set to 2 through the registry and read back");
    const CommandOutcome refused = registry.invoke("pipeline/filter/order", JSONObject{{"value", 99}});
    ok &= expect(!refused && refused.error().code == "invalid_params",
                 std::format("An order of 99 is refused: {} ({})", refused ? std::string() : refused.error().message, refused ? std::string() : refused.error().hint));
    std::println("{}", JSONDocument(registry.find("pipeline/filter/h_freq")->to_json()).to_json(JSONDocument::Compact));
    //! [engine_live_registry]
    if (!parser.value("registry-json").empty()) {
        std::ofstream out(parser.value("registry-json"));
        out << JSONDocument(registry.to_json()).to_json();
        ok &= expect(out.good(), std::format("Registry of {} commands written to {}", registry.size(), parser.value("registry-json")));
    }

    // The view: a thread of its own reads the ring at its own pace and never blocks the graph
    std::atomic<bool> running{true};
    std::vector<double> viewTimes;
    std::vector<double> viewValues;
    std::uint64_t viewFrames = 0;
    std::thread view([&] {
        //! [engine_live_view]
        const std::shared_ptr<DisplayRing> ring = display->ring();
        Eigen::MatrixXd frames;
        std::vector<std::uint64_t> samples;
        while (running.load() || ring->available() > 0) {
            const Eigen::Index n = ring->read(frames, samples);
            for (Eigen::Index k = 0; k < n; ++k) {
                viewTimes.push_back(static_cast<double>(samples[static_cast<std::size_t>(k)]) / sfreq);
                viewValues.push_back(frames(0, k));
            }
            viewFrames += static_cast<std::uint64_t>(n);
            std::this_thread::sleep_for(16ms); // a view repaints at its own rate
        }
        //! [engine_live_view]
    });

    bool ran = false;
    std::thread runner([&] {
        ran = executor->run().has_value();
        running.store(false);
    });

    // While it runs: change the filter through the registry, the averages and the epoch length through the executor
    while (executor->stats().next_sample < static_cast<std::uint64_t>(4.0 * sfreq) && running.load()) {
        std::this_thread::sleep_for(5ms);
    }
    //! [engine_live_registry_invoke]
    const CommandOutcome lowered = registry.invoke("pipeline/filter/h_freq", JSONObject{{"value", 8.0}, {"at", "now"}});
    //! [engine_live_registry_invoke]
    ok &= expect(lowered.has_value(), std::format("pipeline/filter/h_freq set to 8 Hz while the graph runs: {}", lowered ? JSONDocument(lowered->to_object()).to_json(JSONDocument::Compact) : lowered.error().message));
    const auto fewer = executor->set_parameter("average", "averages", std::int64_t{10});
    while (executor->stats().next_sample < static_cast<std::uint64_t>(8.0 * sfreq) && running.load()) {
        std::this_thread::sleep_for(5ms);
    }
    //! [engine_live_results]
    // Any thread reads the newest evoked responses the real-time thread published, without waiting for it
    EvokedSet evokedSoFar;
    const std::uint64_t version = average->latest(evokedSoFar);
    //! [engine_live_results]
    ok &= expect(version > 0 && !evokedSoFar.evoked.empty(),
                 std::format("While running: evoked responses of {} codes published {} times, newest {} epochs of code {}", evokedSoFar.evoked.size(), version,
                             evokedSoFar.evoked.empty() ? 0 : evokedSoFar.evoked.front().nave, evokedSoFar.evoked.empty() ? std::string("-") : evokedSoFar.evoked.front().comment));
    const auto longer = executor->set_parameter("average", "post_stim", std::int64_t{std::lround(0.4 * sfreq)});
    runner.join();
    view.join();

    //! [engine_live_commits]
    std::vector<ParameterCommit> commits = executor->retire_parameters();
    for (const ParameterCommit& commit : commits) {
        std::println("  {}/{} = {} from sample {} (block {}{})", commit.node, commit.parameter, value_text(commit.value), commit.sample,
                     commit.block, commit.restarted ? ", restart" : "");
    }
    //! [engine_live_commits]
    const RunStats stats = executor->stats();
    const auto changed = std::ranges::find(commits, std::string("h_freq"), &ParameterCommit::parameter);
    ok &= expect(lowered && fewer && longer && commits.size() == 3 && changed != commits.end(),
                 std::format("Three changes took effect at block boundaries; the cut-off from sample {} ({:.2f} s)", changed != commits.end() ? changed->sample : 0,
                             changed != commits.end() ? static_cast<double>(changed->sample) / sfreq : 0.0));
    ok &= expect(ran && stats.gaps == 0 && stats.swaps == 1 && stats.samples > 0,
                 std::format("{} samples in {} blocks, one graph swapped in for the new epoch length, no gap", stats.samples, stats.blocks));
    ok &= expect(viewFrames + display->overruns() == (stats.samples + 3) / 4,
                 std::format("The view read {} frames of every 4th sample, {} dropped", viewFrames, display->overruns()));
    const auto replaced = executor->graph()->node_as<EvokedStream>("average");
    EvokedSet finalEvoked;
    ok &= expect(replaced && replaced != average && replaced->latest(finalEvoked) > 0 && replaced->settings().post_stim == std::lround(0.4 * sfreq),
                 std::format("The rebuilt averaging node publishes epochs of {} samples", replaced ? replaced->settings().post_stim : 0));
    ParameterTree saved;
    ok &= expect(executor->graph()->store_parameters(saved) == 3 && saved.param("filter/h_freq").to_double() == 8.0,
                 "The values in effect are saved into a parameter tree, so the setup reloads with them");
    const CommandOutcome summary = registry.invoke("pipeline/average/results/evoked");
    ok &= expect(summary.has_value(), std::format("pipeline/average/results/evoked: {}", summary ? JSONDocument(summary->to_object()).to_json(JSONDocument::Compact) : summary.error().message));

    //! [engine_live_geometry]
    // A volume stream: one channel per voxel, x fastest; the geometry travels with the stream into the engine
    StreamInfo volume;
    volume.name = "bold";
    volume.sfreq = 0.5;
    volume.channels.resize(64 * 64 * 30);
    volume.geometry.kind = StreamGeometryKind::Volume;
    volume.geometry.shape = {64, 64, 30};
    volume.geometry.voxelSize = {3.0, 3.0, 4.0};
    volume.geometry.affine = {3.0, 0.0, 0.0, -96.0, 0.0, 3.0, 0.0, -96.0, 0.0, 0.0, 4.0, -60.0, 0.0, 0.0, 0.0, 1.0};
    volume.geometry.frame = "scanner";
    auto writer = StreamWriter::create(volume);
    StreamSource frames(writer->stream(), nullptr);
    const auto signal = frames.prepare({}, 2);
    //! [engine_live_geometry]
    ok &= expect(writer && signal && signal->front().geometry.kind == SignalGeometryKind::Volume && signal->front().geometry.voxel_count() == volume.channels.size(),
                 std::format("A {}x{}x{} volume stream reaches the engine with its geometry", volume.geometry.shape[0], volume.geometry.shape[1],
                             volume.geometry.shape[2]));

    //! [engine_live_shared_display]
    // The acquisition service puts its display rings in named shared memory; a window in another process maps a ring
    // by its name and reads it, without the samples passing the control channel
    auto sharedMemory = std::make_shared<SharedDisplayMemoryProvider>();
    DisplayOutput sharedView(DisplayOutput::Settings{.decimation = 1, .picks = {eeg}, .seconds = 1.0, .name = "service/eeg", .memory = sharedMemory});
    const std::vector<SignalInfo> sharedInput{{.channels = data.rows(), .sfreq = sfreq, .info = nullptr, .geometry = {}}};
    const bool sharedPrepared = sharedView.prepare(sharedInput, 64).has_value();
    const std::vector<BlockView> sharedBlock{BlockView(data.data(), data.rows(), 64, 0, sfreq)};
    const bool sharedWritten = sharedPrepared && sharedView.process(sharedBlock, {}).has_value();
    const std::string segmentName = sharedPrepared ? std::string(sharedView.ring()->memory()->name()) : std::string();
    Eigen::MatrixXd windowFrames;
    std::vector<std::uint64_t> windowSamples;
    Eigen::Index windowRead = 0;
    if (auto windowMemory = SharedDisplayMemory::attach(segmentName)) { // in the window's process
        if (auto windowRing = DisplayRing::attach(*windowMemory)) {
            windowRead = (*windowRing)->read(windowFrames, windowSamples);
        }
    }
    //! [engine_live_shared_display]
    ok &= expect(sharedWritten && windowRead == 64 && windowFrames(0, 63) == data(eeg, 63),
                 std::format("A reader attached to the shared ring '{}' by its name and read {} frames", segmentName, windowRead));

    //! [engine_live_control_channel]
    // The same registry over the control channel: JSON-RPC 2.0 on loopback TCP with a random token, which a client
    // finds in the application's instance file; an agent may only observe until the operator grants it to act
    auto channel = ControlServer::start(registry, ControlServer::Options{.application = "ex_engine_live", .version = "3.0.0", .address = "127.0.0.1", .port = 0, .token = {}, .agents_may_act = false});
    std::atomic<int> clientChanges{0};
    if (channel) {
        (*channel)->set_change_listener([&clientChanges](const ControlChange& change) {
            std::println("  {} '{}' changed {}", to_string(change.client.kind), change.client.name, change.method);
            clientChanges.fetch_add(1);
        });
    }
    ApplicationInstance instance; // as find_instances() reads it from instances/<application>-<pid>.json
    instance.application = "ex_engine_live";
    instance.pid = current_process_id();
    instance.port = channel ? (*channel)->port() : 0;
    instance.token = channel ? (*channel)->token() : std::string();
    auto agent = ControlClient::connect(instance, "assistant", ControlClientKind::Agent);
    const CommandOutcome observed = agent ? (*agent)->call("pipeline/filter/h_freq") : CommandOutcome(std::unexpected(CommandError{}));
    const CommandOutcome forbidden = agent ? (*agent)->call("pipeline/filter/h_freq", JSONObject{{"value", 30.0}}) : CommandOutcome(std::unexpected(CommandError{}));
    if (channel) {
        (*channel)->grant_agents(true); // what the operator's control.grant does
    }
    const CommandOutcome granted = agent ? (*agent)->call("pipeline/filter/h_freq", JSONObject{{"value", 30.0}}) : CommandOutcome(std::unexpected(CommandError{}));
    const std::vector<ControlClientInfo> connected = channel ? (*channel)->clients() : std::vector<ControlClientInfo>{};
    //! [engine_live_control_channel]
    ok &= expect(observed && !forbidden && forbidden.error().code == "forbidden" && granted && clientChanges.load() == 2 && connected.size() == 1,
                 std::format("Over the control channel an agent read the cut-off, was refused to change it ({}), and changed it once granted",
                             forbidden ? std::string() : forbidden.error().message));
    if (agent) {
        (*agent)->close();
    }
    if (channel) {
        (*channel)->stop();
    }

    //! [engine_live_agent_grant]
    // What agents may do (D67): the operator grants for the session, or remembers the grant for the application; a
    // remembered grant never covers stimulation, and the administrator's policy or the consent switch refuses all
    AgentGrant remembered{.refused = false, .remembered = true, .session = SessionGrant::None};
    AgentGrant session{.refused = false, .remembered = false, .session = SessionGrant::Granted};
    AgentGrant policyRefused{.refused = true, .remembered = true, .session = SessionGrant::Granted};
    const ControlCaller caller{.client = ControlClientInfo{}, .grant = remembered}; // what a command handler asks of its caller
    std::println("  remembered grant: {}, session grant: {}, refused: {}", agent_grant_level_name(remembered.level()),
                 agent_grant_level_name(session.level()), agent_grant_level_name(policyRefused.level()));
    //! [engine_live_agent_grant]
    ok &= expect(caller.grant.allows(EffectConfigure) && !caller.grant.allows(EffectStimulate) && session.allows(EffectStimulate) && !policyRefused.allows(EffectConfigure),
                 "A remembered grant lets agents configure but not stimulate; the session grant also stimulates; a refusal allows nothing");

    //! [engine_live_recording]
    // RecordingOutput records its input to FIFF on threads of its own (FIFFRecorder); markers and changes by clients
    // go into the file as annotations at their samples
    const std::filesystem::path recordingDir = std::filesystem::temp_directory_path() / std::format("ex_engine_live_{}", current_process_id());
    RecordingOutput recorder(RecordingOutput::Settings{.file = (recordingDir / "live_raw.fif").string(), .split_size = 2048.0, .recording = true, .ring_seconds = 10.0});
    const std::vector<SignalInfo> recorderInput{{.channels = data.rows(), .sfreq = sfreq, .info = std::make_shared<Info>(raw->info), .geometry = {}}};
    const bool recorderPrepared = recorder.prepare(recorderInput, 100).has_value(); // starts recording: Settings::recording
    for (Eigen::Index first = 0; recorderPrepared && first + 100 <= 1000; first += 100) {
        const std::vector<BlockView> block{BlockView(data.col(first).data(), data.rows(), 100, static_cast<std::uint64_t>(first), sfreq)};
        std::ignore = recorder.process(block, {});
    }
    std::ignore = recorder.annotate("operator: eyes closed", 500);
    const auto recorded = recorder.stop();
    const RecordingStatus finished = recorded ? *recorded : RecordingStatus{};
    //! [engine_live_recording]
    ok &= expect(recorded && finished.samples == 1000 && finished.annotations == 1,
                 std::format("RecordingOutput wrote {} samples and {} annotation to {}", finished.samples, finished.annotations, finished.file));
    std::error_code removed;
    std::filesystem::remove_all(recordingDir, removed);

    // The figure: what the view received, before and after the change of the cut-off
    std::vector<double> beforeTimes;
    std::vector<double> beforeValues;
    std::vector<double> afterTimes;
    std::vector<double> afterValues;
    const double changeTime = changed != commits.end() ? static_cast<double>(changed->sample) / sfreq : 0.0;
    for (std::size_t i = 0; i < viewTimes.size(); ++i) {
        if (viewTimes[i] < changeTime - 2.0 || viewTimes[i] > changeTime + 2.0) {
            continue;
        }
        const bool before = viewTimes[i] < changeTime;
        (before ? beforeTimes : afterTimes).push_back(viewTimes[i]);
        (before ? beforeValues : afterValues).push_back(1e6 * viewValues[i]);
    }
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    viz::LineChart chart;
    chart.set_title(std::format("{} as the view received it, every 4th sample", raw->info.ch_names[static_cast<std::size_t>(eeg)]));
    chart.set_x_label("time (s)");
    chart.set_y_label("µV");
    chart.add_series(beforeTimes, beforeValues, "band-pass 1-40 Hz", viz::Color{70, 130, 180});
    chart.add_series(afterTimes, afterValues, std::format("1-8 Hz from sample {}", changed != commits.end() ? changed->sample : 0), viz::Color{200, 60, 40});
    viz::FigureWriter::save(chart.render(900, 420, metrics, font), "live_cutoff_change",
                            std::format("The upper cut-off of a running filter lowered from 40 to 8 Hz through the command registry; the real-time "
                                        "thread took the change at the block boundary of sample {} ({:.2f} s), and the view, reading a lock-free ring "
                                        "on a thread of its own, shows the smoother trace from there on, after a brief transient: the filter keeps the state of "
                                        "its sections, which the new coefficients first have to settle.",
                                        changed != commits.end() ? changed->sample : 0, changeTime));

    std::println("{}", ok ? "All live engine checks passed." : "live engine checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
