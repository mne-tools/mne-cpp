//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The engine: one replay -> filter -> average graph, offline and in real time, swapped while it runs.
 *
 * The sample recording runs through a causal band-pass filter into a moving average per event code: once read
 * from the file as fast as the nodes compute, once replayed by mne_acq in real time (paced, ten times faster
 * than recorded, so the example stays short). Both runs use the same nodes and give the same evoked responses
 * bit for bit. During the real-time run a second graph, compiled off the running thread, is swapped in at a
 * block boundary; it adds a node of its own and loses no sample. The same graph is then built from an MNA
 * document, and the Engine API runs a command on the result and records it. Then the safety mechanisms: a
 * model that drives a stimulation output is listed, and refused by an application that chooses so, and
 * neurofeedback from a model, clamped to a limit, goes silent in the block its confidence falls below its
 * threshold. Finally a closed loop: replay -> filter -> trigger on a synthetic amplifier whose trigger output is
 * recorded back, every node timed on the cycle counter, and the amplifier-to-output latency of every trial measured
 * on the device's clock. Exits non-zero on any mismatch.
 * With MNE_CPP_FIGURE_DIR set, the evoked response of the two runs is written there as a figure.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/acq.h>
#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/dsp/dsp.h>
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
#include <any>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <iterator>
#include <memory>
#include <print>
#include <set>
#include <string>
#include <string_view>
#include <thread>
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

//! [engine_node]
// A node of one's own: the largest absolute value of its input and the blocks it saw. prepare() is the only place
// that may allocate; process() runs once per block on the real-time thread, allocates nothing and returns its
// errors as values.
class PeakMeter : public Node
{
public:
    NodeSpec spec() const override
    {
        return {.type = "peak_meter", .inputs = {"in"}, .outputs = {}, .delay = 0, .allocation_free = true};
    }

    EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index /*max_samples*/) override
    {
        if (inputs.size() != 1) {
            return engine_error(EngineErrorCode::ShapeMismatch, "a peak meter has one input");
        }
        reset();
        return std::vector<SignalInfo>{}; // a sink: no outputs
    }

    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept MNE_NONBLOCKING override
    {
        if (inputs.size() != 1) {
            return std::unexpected(EngineErrorCode::ShapeMismatch);
        }
        if (blocks == 0) {
            first_sample = inputs.front().first_sample();
        }
        peak = std::max(peak, inputs.front().data().cwiseAbs().maxCoeff());
        ++blocks;
        return {};
    }

    void reset() noexcept override
    {
        blocks = 0;
        peak = 0.0;
    }

    std::uint64_t blocks = 0;       // blocks seen
    std::uint64_t first_sample = 0; // first sample of the first block
    double peak = 0.0;              // largest absolute value
};
//! [engine_node]

//! [engine_safety_nodes]
// A model: its output is an estimated decision with a confidence in [0, 1]. This stand-in passes its input on and is
// confident for its first blocks only, as a decoder that loses track would be.
class TrackingDecoder : public Node
{
public:
    explicit TrackingDecoder(std::uint64_t confident_blocks)
    : m_confidentBlocks(confident_blocks)
    {
    }

    NodeSpec spec() const override
    {
        NodeSpec spec{.type = "tracking_decoder", .inputs = {"in"}, .outputs = {"out", "confidence"}};
        spec.model = true;
        spec.confidence = "confidence";
        return spec;
    }

    EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index /*max_samples*/) override
    {
        reset();
        return std::vector<SignalInfo>{inputs.front(), SignalInfo{.channels = 1, .sfreq = inputs.front().sfreq, .info = nullptr, .geometry = {}}};
    }

    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override
    {
        outputs[0].data() = inputs.front().data();
        outputs[1].data().setConstant(m_blocks++ < m_confidentBlocks ? 0.9 : 0.3);
        return {};
    }

    void reset() noexcept override
    {
        m_blocks = 0;
    }

private:
    std::uint64_t m_confidentBlocks;
    std::uint64_t m_blocks = 0;
};

// An output to a person, e.g. auditory feedback or a stimulator; it counts the blocks it delivered and those it got
// silent (zeros), which is what the engine gives it by default during an incident.
class DeliveryMeter : public Node
{
public:
    explicit DeliveryMeter(PersonOutput person)
    : m_person(person)
    {
    }

    NodeSpec spec() const override
    {
        NodeSpec spec{.type = "delivery_meter", .inputs = {"in"}, .outputs = {}};
        spec.person_output = m_person;
        return spec;
    }

    EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> /*inputs*/, Eigen::Index /*max_samples*/) override
    {
        reset();
        return std::vector<SignalInfo>{};
    }

    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept MNE_NONBLOCKING override
    {
        if (inputs.front().data().cwiseAbs().maxCoeff() > 0.0) {
            ++delivered;
        } else {
            ++silent;
        }
        return {};
    }

    void reset() noexcept override
    {
        delivered = 0;
        silent = 0;
    }

    std::uint64_t delivered = 0; // blocks with signal
    std::uint64_t silent = 0;    // blocks of zeros

private:
    PersonOutput m_person;
};
//! [engine_safety_nodes]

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

/** Whether @p a and @p b hold the same doubles bit for bit. */
bool same_bits(const Eigen::Ref<const Eigen::MatrixXd>& a, const Eigen::Ref<const Eigen::MatrixXd>& b)
{
    if (a.rows() != b.rows() || a.cols() != b.cols()) {
        return false;
    }
    for (Eigen::Index c = 0; c < a.cols(); ++c) {
        for (Eigen::Index r = 0; r < a.rows(); ++r) {
            if (std::bit_cast<std::uint64_t>(a(r, c)) != std::bit_cast<std::uint64_t>(b(r, c))) {
                return false;
            }
        }
    }
    return true;
}

bool bit_identical(const EvokedSet& a, const EvokedSet& b)
{
    if (a.evoked.size() != b.evoked.size() || a.evoked.empty()) {
        return false;
    }
    for (std::size_t i = 0; i < a.evoked.size(); ++i) {
        const Evoked& x = a.evoked[i];
        const Evoked& y = b.evoked[i];
        if (x.nave != y.nave || x.data.size() != y.data.size() ||
            !same_bits(x.data, y.data)) {
            return false;
        }
    }
    return true;
}

PipelinePort stream_port(std::string name, PortDirection direction, std::string from = {}, std::string fromPort = {})
{
    PipelinePort port;
    port.name = std::move(name);
    port.direction = direction;
    port.data_kind = PortDataKind::RealTimeStream;
    port.source_node_id = std::move(from);
    port.source_port_name = std::move(fromPort);
    return port;
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser("Runs one replay -> filter -> average graph offline and in real time.");
    parser.add_option({{"data"}, "MNE-CPP test data <dir>.", "dir", (executable_dir() / ".." / "resources" / "data" / "mne-cpp-test-data").string()});
    parser.add_option({{"speed"}, "Pace of the real-time replay relative to the recording.", "factor", "10"});
    if (!parser.parse(argc, argv)) {
        std::println(stderr, "{}", parser.error_text());
        return EXIT_FAILURE;
    }
    const std::string path = (std::filesystem::path(parser.value("data")) / "MEG" / "sample" / "sample_audvis_trunc_raw.fif").string();
    const std::string speed = parser.value("speed");
    bool ok = true;

    // The event codes of the recording, to declare them to the averaging node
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
    std::println("{}: {} channels, {} samples at {:.1f} Hz, {} event codes", path, raw->info.chs.size(), data.cols(), sfreq, codes.size());

    //! [engine_graph]
    // replay -> causal band-pass 1-40 Hz -> moving average of the newest 50 epochs of every event code (more than the
    // recording holds), 100 ms before to 500 ms after the onset; the average keeps that many epochs in memory
    const auto make_filter = [] {
        return std::make_shared<FilterStream>(FilterStream::Settings{.type = IIRFilter::BandPass, .order = 4, .l_freq = 1.0, .h_freq = 40.0});
    };
    const auto make_average = [&] {
        return std::make_shared<EvokedStream>(EvokedStream::Settings{.pre_stim = static_cast<int>(std::lround(0.1 * sfreq)),
                                                                     .post_stim = static_cast<int>(std::lround(0.5 * sfreq)),
                                                                     .trigger_channel = trigger,
                                                                     .averages = 50,
                                                                     .baseline = std::pair(-0.1f, 0.0f),
                                                                     .event_codes = codes});
    };
    const auto make_graph = [](std::shared_ptr<SourceNode> source, std::shared_ptr<FilterStream> filter, std::shared_ptr<EvokedStream> average) {
        NodeGraph graph;
        graph.add("source", std::move(source)).add("filter", std::move(filter)).add("average", std::move(average));
        graph.connect("source", "filter").connect("filter", "average");
        return graph;
    };

    // Offline: the file read block by block as fast as the nodes compute
    auto offlineAverage = make_average();
    auto offline = CompiledGraph::compile(make_graph(*RecordingSource::open(path), make_filter(), offlineAverage), {.block_size = 64});
    //! [engine_graph]
    if (!offline) {
        std::println(stderr, "{}", offline.error().message);
        return EXIT_FAILURE;
    }
    const auto t0 = std::chrono::steady_clock::now();
    const auto offlineStats = BlockExecutor(*offline).run();
    const double offlineSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    ok &= expect(offlineStats && offlineStats->samples == static_cast<std::uint64_t>(data.cols()) && (*offline)->allocation_free(),
                 std::format("Offline: {} blocks of 64 samples in {:.3f} s; every node allocation-free per block", offlineStats ? offlineStats->blocks : 0,
                             offlineSeconds));

    //! [engine_run]
    // Real time: the same nodes on an acquisition stream, here a fiff:// replay paced by mne_acq
    auto replay = StreamSource::open(std::format("fiff://{}?realtime=1&speed={}", path, speed));
    if (!replay) {
        std::println(stderr, "{}", replay.error().message);
        return EXIT_FAILURE;
    }
    auto filter = make_filter();
    auto liveAverage = make_average();
    auto live = CompiledGraph::compile(make_graph(*replay, filter, liveAverage), {.block_size = 64});
    if (!live) {
        std::println(stderr, "{}", live.error().message);
        return EXIT_FAILURE;
    }
    BlockExecutor executor(*live);
    EngineExpected<RunStats> liveStats;
    std::thread runner([&] { liveStats = executor.run({.timeout = 2s}); }); // the real-time thread

    // While it runs, a second graph with a node of its own is compiled here and swapped in between two blocks;
    // it shares the source, the filter and the averaging, which carry their state over
    while (executor.stats().blocks < 20) {
        std::this_thread::sleep_for(1ms);
    }
    auto meter = std::make_shared<PeakMeter>();
    NodeGraph metered = make_graph(*replay, filter, liveAverage);
    metered.add("meter", meter).connect("filter", "meter");
    auto next = CompiledGraph::compile(metered, {.block_size = 64, .running = live->get()});
    const std::uint64_t requestedAt = executor.stats().next_sample;
    const auto swapped = next ? executor.swap(*next) : EngineExpected<void>(std::unexpected(next.error()));
    runner.join();
    //! [engine_run]
    ok &= expect(swapped && liveStats && liveStats->samples == static_cast<std::uint64_t>(data.cols()) && liveStats->gaps == 0 && liveStats->lost == 0 &&
                     liveStats->swaps == 1,
                 std::format("Real time at {}x: {} samples, {} swap, {} gaps, {} lost", speed, liveStats ? liveStats->samples : 0, liveStats ? liveStats->swaps : 0,
                             liveStats ? liveStats->gaps : 0, liveStats ? liveStats->lost : 0));
    ok &= expect(meter->blocks > 0 && meter->first_sample >= requestedAt && meter->peak > 0.0,
                 std::format("The swapped-in peak meter started at sample {} (swap requested at {}) and saw {} blocks", meter->first_sample, requestedAt,
                             meter->blocks));
    ok &= expect(bit_identical(offlineAverage->evoked(), liveAverage->evoked()),
                 std::format("Offline and real-time evoked responses of {} event codes are bit-identical", offlineAverage->evoked().evoked.size()));

    //! [engine_mna]
    // The same graph as an MNA document: nodes by type, attributes from the document, built by the NodeRegistry
    PipelineGraph document;
    PipelineNode source;
    source.id = "source";
    source.op_type = "recording_source";
    source.attributes = JSONObject{{"path", path}};
    source.outputs.push_back(stream_port("out", PortDirection::Output));
    PipelineNode band;
    band.id = "filter";
    band.op_type = "filter_bandpass";
    band.attributes = JSONObject{{"l_freq", 1.0}, {"h_freq", 40.0}};
    band.inputs.push_back(stream_port("raw_data", PortDirection::Input, "source", "out"));
    band.outputs.push_back(stream_port("filtered", PortDirection::Output));
    JSONArray eventCodes;
    for (const int code : codes) {
        eventCodes.push_back(code);
    }
    JSONArray baseline;
    baseline.push_back(-0.1);
    baseline.push_back(0.0);
    PipelineNode average;
    average.id = "average";
    average.op_type = "evoked_stream";
    average.attributes = JSONObject{{"pre_stim", offlineAverage->settings().pre_stim},
                                    {"post_stim", offlineAverage->settings().post_stim},
                                    {"trigger_channel", trigger},
                                    {"averages", 50},
                                    {"baseline", baseline},
                                    {"event_codes", eventCodes}};
    average.inputs.push_back(stream_port("in", PortDirection::Input, "filter", "filtered"));
    for (PipelineNode* node : {&source, &band, &average}) {
        node->exec_mode = ExecutionMode::Stream;
        document.add_node(std::move(*node));
    }
    Engine engine;
    auto fromDocument = engine.compile(document, {.block_size = 64});
    //! [engine_mna]
    const std::shared_ptr<EvokedStream> documentAverage = fromDocument ? (*fromDocument)->node_as<EvokedStream>("average") : nullptr;
    ok &= expect(fromDocument && BlockExecutor(*fromDocument).run() && documentAverage && bit_identical(documentAverage->evoked(), offlineAverage->evoked()),
                 "The graph of the MNA document computes the same evoked responses");

    //! [engine_api]
    // The Engine API: data by name, commands from the operation registry, a history that is an MNA graph
    OperationSchema peakSchema;
    peakSchema.op_type = "ex_evoked_peak";
    peakSchema.input_ports = {{"evoked", PortDataKind::Evoked, true, "Evoked response"}};
    peakSchema.output_ports = {{"peak", PortDataKind::Custom, true, "Largest absolute value"}};
    OperationRegistry::instance().register_op(peakSchema);
    OperationRegistry::instance().register_op_func("ex_evoked_peak", [](const PortValues& inputs, const JSONObject&) -> PortValues {
        const auto& evoked = std::any_cast<const std::shared_ptr<const Evoked>&>(inputs.at("evoked"));
        return {{"peak", evoked->data.cwiseAbs().maxCoeff()}};
    });
    const DataHandle response = engine.put("first_event", std::make_shared<const Evoked>(liveAverage->evoked().evoked.front()));
    const auto peak = engine.dispatch({.command = "ex_evoked_peak", .inputs = {{"evoked", response}}, .id = "peak"});
    const JSONObject summary = engine.inspect(response).value_or(JSONObject());
    const PipelineGraph history = engine.history_graph();
    //! [engine_api]
    const double* peakValue = peak ? engine.get_as<double>(peak->outputs.at("peak")) : nullptr;
    ok &= expect(peakValue && summary["nave"].to_int() == liveAverage->evoked().evoked.front().nave && history.nodes().size() == 1,
                 std::format("Engine: inspect sees {} averaged epochs, the command found a peak of {:.3g}, the history has {} node",
                             summary["nave"].to_int(), peakValue ? *peakValue : 0.0, history.nodes().size()));

    //! [engine_safety]
    // Safety: the engine provides the mechanisms, the application decides. A model that drives a stimulation output
    // compiles by default and its path is listed for the application to show or audit; this application refuses it
    NodeGraph stimulating;
    stimulating.add("source", *RecordingSource::open(path))
        .add("decoder", std::make_shared<TrackingDecoder>(20))
        .add("tacs", std::make_shared<DeliveryMeter>(PersonOutput::Stimulation));
    stimulating.connect("source", "decoder").connect("decoder", "out", "tacs", "in");
    const auto listed = CompiledGraph::compile(stimulating, {.block_size = 64});
    const SafetyPolicy noModelStimulation{.model_to_stimulation = ModelStimulationRule::Refuse};
    const auto refused = CompiledGraph::compile(stimulating, {.block_size = 64, .safety = noModelStimulation});

    // Neurofeedback from the model, with the risk controls of this application: samples above 1 (in the unit of the
    // signal) are clamped, and once the decoder's confidence falls below 0.5 the feedback receives zeros from that
    // block on (the default reaction), until the operator resumes it (CompiledGraph::resume_person_outputs())
    auto feedback = std::make_shared<DeliveryMeter>(PersonOutput::Sensory);
    NodeGraph neurofeedback;
    neurofeedback.add("source", *RecordingSource::open(path)).add("decoder", std::make_shared<TrackingDecoder>(20)).add("feedback", feedback);
    neurofeedback.connect("source", "decoder").connect("decoder", "out", "feedback", "in");
    neurofeedback.set_policy("decoder", NodePolicy{.confidence_threshold = 0.5});
    NodePolicy feedbackPolicy;
    feedbackPolicy.output.limit.amplitude = 1.0;
    neurofeedback.set_policy("feedback", feedbackPolicy);
    auto guarded = CompiledGraph::compile(neurofeedback, {.block_size = 64, .safety = noModelStimulation});
    const auto guardedStats = guarded ? BlockExecutor(*guarded).run({.max_blocks = 40}) : EngineExpected<RunStats>(std::unexpected(guarded.error()));
    const std::vector<ExecutionEvent> safety = guarded ? (*guarded)->take_events() : std::vector<ExecutionEvent>{};
    //! [engine_safety]
    const auto incident = std::ranges::find(safety, ExecutionEventKind::IncidentConfidence, &ExecutionEvent::kind);
    ok &= expect(listed && (*listed)->model_stimulation_paths().size() == 1 && !refused && refused.error().code == EngineErrorCode::InvalidGraph,
                 std::format("Model-driven stimulation listed by default, refused by the application: {}", refused ? "nothing" : refused.error().message));
    ok &= expect(guardedStats && feedback->delivered == 20 && feedback->silent == 20 && incident != safety.end() && incident->block == 20,
                 std::format("Neurofeedback: {} blocks delivered, {} silent after the decoder's confidence fell; {} events ({})", feedback->delivered,
                             feedback->silent, safety.size(), incident == safety.end() ? "no incident" : to_string(incident->kind)));
    //! [acq_output_capture]
    // An output stream recorded back: every sample the device emits, fill included, lands in "<name>_capture" at
    // the same sample index (a backend creates it with DeviceBackend::addCapturedOutputStream())
    StreamInfo lineInfo;
    lineInfo.name = "stim_out";
    lineInfo.direction = StreamDirection::Output;
    lineInfo.format = SampleFormat::Float32;
    lineInfo.sfreq = 1000.0;
    StreamChannelInfo lineChannel;
    lineChannel.name = "TRG OUT";
    lineChannel.kind = StreamChannelKind::TriggerOut;
    lineInfo.channels.push_back(lineChannel);
    auto line = OutputCapture::create(lineInfo);
    auto lineWriter = line->output().writer();
    auto recorded = line->capture().reader(StreamReader::ReadMode::Lossless);
    if (auto pulse = lineWriter->beginWriteAt(5, 2, 0ns)) { // the application: a pulse of two samples at sample 5
        const std::array<float, 2> high{1.0F, 1.0F};
        static_cast<void>(encode(StridedMatrixRef<const float>::columnMajor(high.data(), 1, high.size()), *pulse));
        lineWriter->commit(high.size());
    }
    static_cast<void>(line->play(10)); // the device thread: emits samples 0-9, zero where nothing was committed
    std::array<float, 10> emitted{};
    const auto read = recorded->read(StridedMatrixRef<float>::columnMajor(emitted.data(), 1, emitted.size()), 1s);
    const OutputCaptureStats lineStats = line->stats(); // 7 played (the pulse and the silence before it), 3 filled
    //! [acq_output_capture]
    ok &= expect(read && read->samples == emitted.size() && emitted[4] == 0.0F && emitted[5] == 1.0F && emitted[6] == 1.0F && emitted[7] == 0.0F &&
                     lineStats.played == 7 && lineStats.fill == 3,
                 "OutputCapture recorded the pulse at samples 5 and 6 of what the device emitted");

    //! [engine_trigger_output]
    // Closed loop: replay -> filter -> trigger on a device whose trigger output is recorded back, every node timed
    auto amplifier = AcquisitionDevice::open("synthetic://?eeg=2&sfreq=2000&block=10&interval=0.05&seed=3&trigger_out=1");
    if (!amplifier) {
        std::println(stderr, "{}", amplifier.error().text());
        return EXIT_FAILURE;
    }
    const SampleStream eeg = amplifier->stream(0); // two EEG channels and STI 014
    auto triggers = eeg.reader(StreamReader::ReadMode::Lossless);
    auto captured = amplifier->findStream("trigger_out_capture").reader(StreamReader::ReadMode::Lossless);
    auto stimulator = std::make_shared<TriggerOutput>(amplifier->findStream("trigger_out"),
                                                      TriggerOutput::Settings{.channel = 2, .threshold = 0.5, .pulse_samples = 4, .value = 1.0, .event_code = 1});
    NodeGraph loop;
    loop.add("source", std::make_shared<StreamSource>(eeg, nullptr, StreamSource::Settings{.gating = false, .low_latency = true}))
        .add("filter", make_filter())
        .add("trigger", stimulator)
        .connect("source", "filter")
        .connect("filter", "trigger");
    NodePolicy budget;
    budget.budget = 1ms; // per node and block, a fifth of the block period of 5 ms
    for (const char* id : {"source", "filter", "trigger"}) {
        loop.set_policy(id, budget);
    }
    CompileOptions timing;
    timing.block_size = 10;
    timing.timing = true; // every node and block on the cycle counter, into per-thread rings
    auto timed = CompiledGraph::compile(loop, timing);
    if (!timed || !triggers || !captured) {
        std::println(stderr, "Cannot build the closed loop");
        return EXIT_FAILURE;
    }
    static_cast<void>(amplifier->start());
    RunOptions oneSecond;
    oneSecond.max_blocks = 200;
    const auto loopStats = BlockExecutor(*timed).run(oneSecond);
    std::this_thread::sleep_for(50ms); // the device emits the last pulses
    static_cast<void>(amplifier->stop());
    const NodeStats filterTime = (*timed)->node_stats("filter");
    std::println("  filter: p50 {} ns, p99 {} ns, p99.9 {} ns of {} blocks", filterTime.timing.p50.count(), filterTime.timing.p99.count(),
                 filterTime.timing.p999.count(), filterTime.timing.count);
    //! [engine_trigger_output]
    // Amplifier to output: each captured pulse against the latest trigger before it, both on the device's clock
    std::vector<std::uint64_t> onsets;
    while (auto view = triggers->acquire(1, 0ns)) {
        for (std::size_t e = 0; e < view->events().size(); ++e) {
            if (view->events()[e].code > 0 && loopStats && view->events()[e].sample < loopStats->next_sample) {
                onsets.push_back(view->events()[e].sample);
            }
        }
        static_cast<void>(triggers->release(*view));
    }
    DurationHistogram latency;
    bool high = false;
    while (auto view = captured->acquire(1, 0ns)) {
        std::vector<float> values(view->sampleCount());
        static_cast<void>(decode(*view, StridedMatrixRef<float>::columnMajor(values.data(), 1, values.size())));
        for (std::size_t i = 0; i < values.size(); ++i) {
            const std::uint64_t at = view->firstSample() + i;
            const auto before = std::ranges::upper_bound(onsets, at);
            if (values[i] >= 0.5F && !high && before != onsets.begin()) {
                latency.record(std::chrono::nanoseconds(std::llround(1e9 * static_cast<double>(at - *std::prev(before)) / 2000.0)));
            }
            high = values[i] >= 0.5F;
        }
        static_cast<void>(captured->release(*view));
    }
    const DurationSummary endToEnd = latency.summary();
    // The block has to fill and the device's output FIFO holds one block: typically at least 5.5 ms. A loaded machine
    // misses a few, and a pulse delayed past the next trigger is measured from that trigger, so only the median is bound
    ok &= expect(loopStats && filterTime.timing.count == loopStats->blocks && 2 * endToEnd.count >= onsets.size() && endToEnd.p50 >= 5500us,
                 std::format("Closed loop: {} of {} triggers answered, {} of {} blocks timed, amplifier to output min {:.2f} ms, p50 {:.2f} ms, p99 {:.2f} ms",
                             endToEnd.count, onsets.size(), filterTime.timing.count, loopStats ? loopStats->blocks : 0,
                             static_cast<double>(endToEnd.min.count()) / 1e6, static_cast<double>(endToEnd.p50.count()) / 1e6,
                             static_cast<double>(endToEnd.p99.count()) / 1e6));

    // The figure: the largest EEG channel of the first event code, offline and in real time on top of each other
    const Evoked& offlineEvoked = offlineAverage->evoked().evoked.front();
    const Evoked& liveEvoked = liveAverage->evoked().evoked.front();
    Eigen::Index channel = 0;
    double largest = 0.0;
    for (Eigen::Index row = 0; row < offlineEvoked.data.rows(); ++row) {
        if (raw->info.chs[static_cast<std::size_t>(row)].kind == FIFFV_EEG_CH && offlineEvoked.data.row(row).cwiseAbs().maxCoeff() > largest) {
            largest = offlineEvoked.data.row(row).cwiseAbs().maxCoeff();
            channel = row;
        }
    }
    // The truncated test recording holds EEG of tens of nanovolts; full recordings are in microvolts
    const bool nano = largest < 1e-6;
    const double scale = nano ? 1e9 : 1e6;
    const char* unit = nano ? "nV" : "µV";
    std::vector<double> ms(static_cast<std::size_t>(offlineEvoked.times.size()));
    std::vector<double> offlineTrace(ms.size());
    std::vector<double> liveTrace(ms.size());
    for (std::size_t i = 0; i < ms.size(); ++i) {
        const auto column = static_cast<Eigen::Index>(i);
        ms[i] = 1000.0 * offlineEvoked.times(column);
        offlineTrace[i] = scale * offlineEvoked.data(channel, column);
        liveTrace[i] = scale * liveEvoked.data(channel, column);
    }
    const std::string& channelName = raw->info.ch_names[static_cast<std::size_t>(channel)];
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    viz::LineChart chart;
    chart.set_title(std::format("Evoked response of event {} at {}, {} epochs", offlineEvoked.comment, channelName, offlineEvoked.nave));
    chart.set_x_label("time relative to the onset (ms)");
    chart.set_y_label(unit);
    chart.add_series(ms, offlineTrace, "offline: recording read as fast as possible", viz::Color{70, 130, 180});
    chart.add_series(ms, liveTrace, std::format("real time: fiff:// replay at {}x, one graph swap", speed), viz::Color{200, 60, 40}, viz::LineStyle::Dash);
    viz::FigureWriter::save(chart.render(900, 460, metrics, font), "offline_and_real_time",
                            std::format("The same replay -> filter -> average graph offline (blue) and in real time (red dashed): the evoked "
                                        "responses agree bit for bit, here event {} at {} with a peak of {:.2f} {}.",
                                        offlineEvoked.comment, channelName, scale * largest, unit));

    std::println("{}", ok ? "All engine checks passed." : "engine checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
