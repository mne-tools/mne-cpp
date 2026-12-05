//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_engine_safety.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests of the safety rules of graph validation: the acceptance of T14.6.
 *
 * A compiled graph lists every path from a model node to a stimulation output and refuses it when the application's
 * safety policy says so; outputs to a person underrun to zero unless a hold is declared; by default an output to a
 * person goes silent in the block in which a node it reads from fails, misses its budget or is a model whose
 * confidence falls below its threshold, or in which it would exceed its energy limit, and stays silent until it is
 * resumed by command, also when a lane of a thread pool returns after the block's deadline; the other reactions,
 * automatic resume and amplitude clamps work as declared, and every action is reported as an ExecutionEvent. The
 * faults are injected into a replay of the sample recording.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/sample_block.h>
#include <mne/acq/sample_stream.h>
#include <mne/acq/stream_info.h>
#include <mne/acq/stream_reader.h>
#include <mne/base/realtime.h>
#include <mne/base/thread_pool.h>
#include <mne/engine/block_executor.h>
#include <mne/engine/compiled_graph.h>
#include <mne/engine/engine_api.h>
#include <mne/engine/execution_event.h>
#include <mne/engine/node.h>
#include <mne/engine/node_policy.h>
#include <mne/engine/nodes/recording_source.h>
#include <mne/mna/engine_setup.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest/QtTest>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;
using namespace std::chrono_literals;

//=============================================================================================================
// HELPERS
//=============================================================================================================

namespace
{

constexpr std::uint64_t kNever = std::numeric_limits<std::uint64_t>::max();
constexpr std::size_t kMaxBlocks = 64;

MNE_NONBLOCKING_UNCHECKED_BEGIN
/** Spins for @p duration, as a node that computes too long would; the clock is read without a system call. */
void spin_for(std::chrono::nanoseconds duration) noexcept MNE_NONBLOCKING
{
    const auto until = std::chrono::steady_clock::now() + duration;
    while (std::chrono::steady_clock::now() < until) {
    }
}
MNE_NONBLOCKING_UNCHECKED_END

/** Largest magnitude of a block. */
double peak_of(const BlockView& block) noexcept MNE_NONBLOCKING
{
    const double* values = block.data().data();
    const Index count = block.channels() * block.samples();
    double peak = 0.0;
    for (Index i = 0; i < count; ++i) {
        peak = std::max(peak, std::fabs(values[i]));
    }
    return peak;
}

/** The ports and safety role of a TestNode. */
struct Role
{
    std::vector<std::string> inputs{"in"};
    std::vector<std::string> outputs{"out"};
    bool model = false;
    bool confidence = false; /**< Adds the output "confidence", one channel. */
    PersonOutput person = PersonOutput::None;
};

/**
 * A node of any role: passes its first input to "out", writes its confidence to "confidence" and records the peak of
 * its first input and its first value per call. It fails call fail_at, spins for slow in call slow_at, and reports
 * the confidence low_value in low_count calls from low_at on.
 */
class TestNode : public Node
{
public:
    explicit TestNode(Role role)
    : m_role(std::move(role))
    {
        if (m_role.confidence) {
            m_role.outputs.emplace_back("confidence");
        }
        m_isConfidence.reserve(m_role.outputs.size());
        for (const std::string& port : m_role.outputs) {
            m_isConfidence.push_back(port == "confidence" ? 1 : 0);
        }
        m_peaks.assign(kMaxBlocks, -1.0);
        m_firsts.assign(kMaxBlocks, 0.0);
    }

    NodeSpec spec() const override
    {
        NodeSpec spec{.type = "test_node", .inputs = m_role.inputs, .outputs = m_role.outputs};
        spec.model = m_role.model;
        spec.confidence = m_role.confidence ? "confidence" : "";
        spec.person_output = m_role.person;
        return spec;
    }

    EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Index /*max_samples*/) override
    {
        std::vector<SignalInfo> outputs;
        outputs.reserve(m_role.outputs.size());
        for (const std::uint8_t confidence : m_isConfidence) {
            outputs.push_back(confidence != 0 ? SignalInfo{.channels = 1, .sfreq = inputs.front().sfreq, .info = nullptr, .geometry = {}} : inputs.front());
        }
        return outputs;
    }

    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override
    {
        const std::uint64_t call = m_calls++;
        if (call < kMaxBlocks) {
            m_peaks[call] = peak_of(inputs.front());
            m_firsts[call] = inputs.front().samples() > 0 ? inputs.front().data()(0, 0) : 0.0;
        }
        if (call == fail_at) {
            return std::unexpected(EngineErrorCode::Failed);
        }
        if (call == slow_at) {
            spin_for(slow);
        }
        const double* in = inputs.front().data().data();
        for (std::size_t p = 0; p < outputs.size(); ++p) {
            double* out = outputs[p].data().data();
            const Index count = outputs[p].channels() * outputs[p].samples();
            const double confidence = call >= low_at && call - low_at < low_count ? low_value : 0.9;
            for (Index i = 0; i < count; ++i) {
                out[i] = m_isConfidence[p] != 0 ? confidence : in[i];
            }
        }
        return {};
    }

    void reset() noexcept override
    {
        m_calls = 0;
    }

    /** @param[in] call   A call. @return The peak of the first input in it; -1 if it did not happen. */
    double peak(std::uint64_t call) const
    {
        return call < kMaxBlocks ? m_peaks[call] : -1.0;
    }

    /** @param[in] call   A call. @return The first value of the first input in it. */
    double first(std::uint64_t call) const
    {
        return call < kMaxBlocks ? m_firsts[call] : 0.0;
    }

    std::uint64_t fail_at = kNever;   /**< Call that fails. */
    std::uint64_t slow_at = kNever;   /**< Call that spins for slow. */
    std::chrono::nanoseconds slow{0}; /**< How long. */
    std::uint64_t low_at = kNever;    /**< Call that reports low_value as its confidence. */
    double low_value = 0.2;           /**< The low confidence. */
    std::uint64_t low_count = 1;      /**< Calls that report it. */

private:
    Role m_role;
    std::vector<std::uint8_t> m_isConfidence;
    std::vector<double> m_peaks;
    std::vector<double> m_firsts;
    std::uint64_t m_calls = 0;
};

/** An output to a person through the senses that writes its input into an acquisition output stream. */
class StreamSink : public Node
{
public:
    explicit StreamSink(StreamWriter& writer)
    : m_writer(&writer)
    {
    }

    NodeSpec spec() const override
    {
        NodeSpec spec{.type = "test_stream_sink", .inputs = {"in"}, .outputs = {}};
        spec.person_output = PersonOutput::Sensory;
        return spec;
    }

    EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Index /*max_samples*/) override
    {
        if (inputs.front().channels != static_cast<Index>(m_writer->stream().info()->channelCount())) {
            return engine_error(EngineErrorCode::ShapeMismatch, "the stream has other channels");
        }
        return std::vector<SignalInfo>{};
    }

    // The writer of an output stream with a timeout of 0 neither waits nor allocates; the analysis cannot see it
    MNE_NONBLOCKING_UNCHECKED_BEGIN
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept MNE_NONBLOCKING override
    {
        const BlockView& input = inputs.front();
        auto view = m_writer->beginWrite(static_cast<std::size_t>(input.samples()), 0ns);
        if (!view) {
            return std::unexpected(EngineErrorCode::Failed);
        }
        Index t = 0;
        for (std::size_t p = 0; p < view->partCount(); ++p) {
            const SampleBlockWritePart& part = view->part(p);
            for (std::size_t s = 0; s < part.samples; ++s, ++t) {
                for (Index c = 0; c < input.channels(); ++c) {
                    const double value = input.data()(c, t);
                    std::memcpy(part.at(static_cast<std::size_t>(c), s), &value, sizeof(value));
                }
            }
        }
        m_writer->commit(static_cast<std::size_t>(input.samples()));
        return {};
    }
    MNE_NONBLOCKING_UNCHECKED_END

    void reset() noexcept override
    {
    }

private:
    StreamWriter* m_writer;
};

/** Channels by samples; row c, column t holds t + 1 + 1000 c, so no sample is zero. */
std::shared_ptr<RecordingSource> ramp(Index samples, double sfreq = 1000.0, Index channels = 1)
{
    MatrixXd data(channels, samples);
    for (Index t = 0; t < samples; ++t) {
        for (Index c = 0; c < channels; ++c) {
            data(c, t) = static_cast<double>(t + 1) + 1000.0 * static_cast<double>(c);
        }
    }
    return std::make_shared<RecordingSource>(std::move(data), nullptr, sfreq);
}

std::shared_ptr<TestNode> node(Role role)
{
    return std::make_shared<TestNode>(std::move(role));
}

Role model_role()
{
    return {.model = true, .confidence = true};
}

Role person_role(PersonOutput person)
{
    return {.outputs = {}, .person = person};
}

/** Index of @p id in the order of @p graph. */
std::int64_t index_in(const CompiledGraph& graph, std::string_view id)
{
    return std::distance(graph.order().begin(), std::ranges::find(graph.order(), id));
}

/** The events of @p kind. */
std::vector<ExecutionEvent> events_of(const std::vector<ExecutionEvent>& events, ExecutionEventKind kind)
{
    std::vector<ExecutionEvent> found;
    std::ranges::copy_if(events, std::back_inserter(found), [kind](const ExecutionEvent& event) { return event.kind == kind; });
    return found;
}

/** A replay of the sample recording: source -> chain -> cause, which feeds "out" to a person and "display". */
struct Replay
{
    NodeGraph graph;
    std::shared_ptr<TestNode> cause;
    std::shared_ptr<TestNode> output;
    std::shared_ptr<TestNode> display;
};

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestEngineSafety
 *
 * @brief Tests of the safety rules of the engine (T14.6).
 */
class TestEngineSafety : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void modelToStimulationFollowsThePolicy();
    void modelReachesPersonThroughTheSenses();
    void personOutputsAreEssential();
    void confidencePortsAndThresholdsAreChecked();
    void personOutputStreamsUnderrunToZero();
    void acceptance_faultSilencesWithinOneBlock();
    void acceptance_faultSilencesOnLanes();
    void acceptance_lateLaneSilencesWithoutSleeping();
    void acceptance_missedDeadlineSilencesWithinOneBlock();
    void acceptance_lowConfidenceSilencesWithinOneBlock();
    void silenceReturnsWhileItsCausePersists();
    void swapKeepsOutputsSilent();
    void amplitudeLimitClamps();
    void energyLimitSilencesWithinOneBlock();
    void outputSafetyNeedsAnOutputToAPerson();
    void reactionsHoldAndContinue();
    void reactionHandlerWritesTheOutput();
    void automaticResumeWhenTheCauseClears();
    void safetySettingsRoundTripThroughSetups();

private:
    /** A replay of the recording; @p model makes "cause" a model with a confidence output. */
    Replay replay(bool model) const;

    /** Runs @p blocks blocks of @p graph. */
    static void run(const std::shared_ptr<CompiledGraph>& graph, std::uint64_t blocks);

    std::string m_path;
};

//=============================================================================================================

void TestEngineSafety::initTestCase()
{
    m_path = (QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif").toStdString();
    QVERIFY2(RecordingSource::open(m_path), "the sample data is missing");
}

//=============================================================================================================

Replay TestEngineSafety::replay(bool model) const
{
    Replay r;
    r.cause = node(model ? model_role() : Role{});
    r.output = node(person_role(PersonOutput::Sensory));
    r.display = node(person_role(PersonOutput::None));
    r.graph.add("source", *RecordingSource::open(m_path));
    r.graph.add("chain", node({}));
    r.graph.add("cause", r.cause);
    r.graph.add("out", r.output);
    r.graph.add("display", r.display);
    r.graph.connect("source", "chain").connect("chain", "cause").connect("cause", "out", "out", "in").connect("cause", "out", "display", "in");
    return r;
}

//=============================================================================================================

void TestEngineSafety::run(const std::shared_ptr<CompiledGraph>& graph, std::uint64_t blocks)
{
    BlockExecutor executor(graph);
    RunOptions options;
    options.max_blocks = blocks;
    const auto stats = executor.run(options);
    QVERIFY(stats);
    QCOMPARE(stats->blocks, blocks);
}

//=============================================================================================================

void TestEngineSafety::modelToStimulationFollowsThePolicy()
{
    const CompileOptions refuse{.safety = {.model_to_stimulation = ModelStimulationRule::Refuse}};

    // Through another node: allowed by default and listed, refused when the application says so
    NodeGraph through;
    through.add("source", ramp(1000)).add("decoder", node(model_role())).add("gain", node({})).add("tacs", node(person_role(PersonOutput::Stimulation)));
    through.connect("source", "decoder").connect("decoder", "out", "gain", "in").connect("gain", "tacs");
    auto allowed = CompiledGraph::compile(through);
    QVERIFY2(allowed, allowed ? "" : allowed.error().message.c_str());
    QVERIFY((*allowed)->model_stimulation_paths() == (std::vector<StringList>{{"decoder", "gain", "tacs"}}));
    auto rejected = CompiledGraph::compile(through, refuse);
    QVERIFY(!rejected);
    QCOMPARE(rejected.error().code, EngineErrorCode::InvalidGraph);
    QVERIFY2(rejected.error().message.find("model node 'decoder' reaches the stimulation output 'tacs' (decoder -> gain -> tacs)") != std::string::npos,
             rejected.error().message.c_str());

    // Directly from its confidence, and through the second input of a node that also reads the source: one path each
    NodeGraph two;
    two.add("source", ramp(1000)).add("decoder", node(model_role())).add("tms", node(person_role(PersonOutput::Stimulation)));
    two.add("mix", node({.inputs = {"a", "b"}})).add("dbs", node(person_role(PersonOutput::Stimulation)));
    two.connect("source", "decoder").connect("decoder", "confidence", "tms", "in");
    two.connect("source", {}, "mix", "a").connect("decoder", "out", "mix", "b").connect("mix", "dbs");
    allowed = CompiledGraph::compile(two);
    QVERIFY(allowed);
    QVERIFY((*allowed)->model_stimulation_paths() == (std::vector<StringList>{{"decoder", "tms"}, {"decoder", "mix", "dbs"}}));
    rejected = CompiledGraph::compile(two, refuse);
    QVERIFY(!rejected);
    QVERIFY(rejected.error().message.find("(decoder -> tms)") != std::string::npos);

    // A model that stimulates by itself
    NodeGraph itself;
    Role stimulatingModel = model_role();
    stimulatingModel.person = PersonOutput::Stimulation;
    itself.add("source", ramp(1000)).add("closed_loop", node(stimulatingModel)).add("display", node(person_role(PersonOutput::None)));
    itself.connect("source", "closed_loop").connect("closed_loop", "out", "display", "in");
    allowed = CompiledGraph::compile(itself);
    QVERIFY(allowed);
    QVERIFY((*allowed)->model_stimulation_paths() == (std::vector<StringList>{{"closed_loop"}}));
    rejected = CompiledGraph::compile(itself, refuse);
    QVERIFY(!rejected);
    QVERIFY(rejected.error().message.find("(closed_loop)") != std::string::npos);

    // Stimulation without a model compiles under either policy and lists no path
    NodeGraph protocol;
    protocol.add("source", ramp(1000)).add("gain", node({})).add("tacs", node(person_role(PersonOutput::Stimulation)));
    protocol.connect("source", "gain").connect("gain", "tacs");
    const auto compiled = CompiledGraph::compile(protocol, refuse);
    QVERIFY2(compiled, compiled ? "" : compiled.error().message.c_str());
    QVERIFY((*compiled)->person_outputs() == StringList{"tacs"});
    QVERIFY((*compiled)->model_stimulation_paths().empty());
    QVERIFY(to_string(PersonOutput::Stimulation) == "Stimulation");
}

//=============================================================================================================

void TestEngineSafety::modelReachesPersonThroughTheSenses()
{
    NodeGraph graph;
    graph.add("source", ramp(1000)).add("decoder", node(model_role())).add("feedback", node(person_role(PersonOutput::Sensory)));
    graph.add("tacs", node(person_role(PersonOutput::Stimulation)));
    graph.connect("source", "decoder").connect("decoder", "out", "feedback", "in").connect("source", "tacs");
    const auto compiled = CompiledGraph::compile(graph);
    QVERIFY2(compiled, compiled ? "" : compiled.error().message.c_str());
    QVERIFY((*compiled)->person_outputs() == (StringList{"feedback", "tacs"}));
    QVERIFY(!(*compiled)->in_incident("feedback"));
    QVERIFY(!(*compiled)->in_incident("decoder"));
    QVERIFY(to_string(PersonOutput::Sensory) == "Sensory");
}

//=============================================================================================================

void TestEngineSafety::personOutputsAreEssential()
{
    // What an output to a person reads from is never degraded: it would hold its last block
    NodeGraph degraded;
    degraded.add("source", ramp(1000)).add("gain", node({})).add("feedback", node(person_role(PersonOutput::Sensory)));
    degraded.connect("source", "gain").connect("gain", "feedback");
    degraded.set_policy("gain", NodePolicy{.degradation_level = 1});
    auto rejected = CompiledGraph::compile(degraded);
    QVERIFY(!rejected);
    QCOMPARE(rejected.error().code, EngineErrorCode::InvalidGraph);
    QVERIFY(rejected.error().message.find("essential node 'feedback'") != std::string::npos);

    // An output to a person is never isolated: its output would come late
    NodeGraph isolated;
    isolated.add("source", ramp(1000)).add("feedback", node(person_role(PersonOutput::Sensory)));
    isolated.connect("source", "feedback");
    isolated.set_policy("feedback", NodePolicy{.isolated = true});
    rejected = CompiledGraph::compile(isolated);
    QVERIFY(!rejected);
    QVERIFY(rejected.error().message.find("output to a person 'feedback'") != std::string::npos);

    // The watchdog never bypasses or stops an output to a person; its own overrun silences it
    NodeGraph watched;
    auto feedback = node(person_role(PersonOutput::Sensory));
    feedback->slow_at = 0;
    feedback->slow = 250ms;
    watched.add("source", ramp(1000)).add("feedback", feedback);
    watched.connect("source", "feedback");
    watched.set_policy("feedback", NodePolicy{.budget = 100ms, .overrun_limit = 1, .overrun = OverrunAction::Stop});
    const auto compiled = CompiledGraph::compile(watched);
    QVERIFY(compiled);
    run(*compiled, 2);
    QCOMPARE((*compiled)->node_stats("feedback").state, NodeState::Active);
    QVERIFY((*compiled)->in_incident("feedback"));
    QCOMPARE(feedback->peak(1), 0.0);
}

//=============================================================================================================

void TestEngineSafety::confidencePortsAndThresholdsAreChecked()
{
    const auto compile_with = [](Role role, NodePolicy policy) {
        NodeGraph graph;
        graph.add("source", ramp(1000)).add("decoder", node(std::move(role))).add("feedback", node(person_role(PersonOutput::Sensory)));
        graph.connect("source", "decoder").connect("decoder", "out", "feedback", "in");
        graph.set_policy("decoder", policy);
        return CompiledGraph::compile(graph);
    };
    QVERIFY(compile_with(model_role(), NodePolicy{.confidence_threshold = 0.5}));
    // A threshold without a confidence port, or outside [0, 1]
    auto rejected = compile_with(Role{.model = true}, NodePolicy{.confidence_threshold = 0.5});
    QVERIFY(!rejected);
    QCOMPARE(rejected.error().code, EngineErrorCode::InvalidParameter);
    rejected = compile_with(model_role(), NodePolicy{.confidence_threshold = 1.5});
    QVERIFY(!rejected);
    QCOMPARE(rejected.error().code, EngineErrorCode::InvalidParameter);
    // A confidence port on a node that is no model
    rejected = compile_with(Role{.confidence = true}, NodePolicy{});
    QVERIFY(!rejected);
    QCOMPARE(rejected.error().code, EngineErrorCode::InvalidGraph);

    // Setup documents carry the threshold
    const auto policy = node_policy_from_json(JSONObject{{"confidence_threshold", 0.75}});
    QVERIFY(policy);
    QCOMPARE(policy->confidence_threshold, 0.75);
    QCOMPARE(node_policy_to_json(*policy)["confidence_threshold"].to_double(), 0.75);
    QVERIFY(!node_policy_to_json(NodePolicy{}).contains("confidence_threshold"));
    QCOMPARE(node_policy_from_json(JSONObject{{"confidence_threshold", 1.5}}).error().code, EngineErrorCode::InvalidParameter);
    QCOMPARE(node_policy_from_json(JSONObject{{"confidence_threshold", "high"}}).error().code, EngineErrorCode::InvalidParameter);
}

//=============================================================================================================

void TestEngineSafety::personOutputStreamsUnderrunToZero()
{
    StreamInfo info;
    info.name = "feedback";
    info.direction = StreamDirection::Output;
    info.format = SampleFormat::Float64;
    info.sfreq = 1000.0;
    StreamChannelInfo channel;
    channel.name = "speaker";
    channel.kind = StreamChannelKind::Audio;
    channel.unit = StreamUnit::Pascal;
    info.channels.push_back(channel);
    QVERIFY(reaches_person(info));

    // Holding the last value is refused for a stream that reaches a person
    StreamInfo holding = info;
    holding.underrunFill = UnderrunFill::HoldLast;
    QCOMPARE(StreamWriter::create(holding).error().code(), StreamErrorCode::InvalidParameter);
    holding.holdLastDeclared = true;
    SampleStreamOptions small;
    small.capacitySamples = 64;
    small.lockMemory = false;
    QVERIFY(StreamWriter::create(holding, small));

    SampleStreamOptions options;
    options.capacitySamples = 1024;
    options.lockMemory = false;
    auto writer = StreamWriter::create(info, options);
    QVERIFY(writer);
    StreamReaderOptions gating;
    gating.gating = true;
    auto device = writer->stream().reader(StreamReader::ReadMode::Lossless, gating);
    auto monitor = writer->stream().reader(StreamReader::ReadMode::Lossless);
    QVERIFY(device && monitor);

    // The graph delivers two blocks; the device plays them, then 30 samples for which the graph delivered nothing
    auto sink = std::make_shared<StreamSink>(*writer);
    NodeGraph graph;
    graph.add("source", ramp(400)).add("speaker", sink);
    graph.connect("source", "speaker");
    const auto compiled = CompiledGraph::compile(graph, CompileOptions{.block_size = 50});
    QVERIFY(compiled);
    BlockExecutor executor(*compiled);
    QVERIFY(executor.run(RunOptions{.max_blocks = 2}));
    auto played = device->acquire(100, 0ns);
    QVERIFY(played);
    QVERIFY(device->release(*played).ok());
    QVERIFY(device->consumeIdle(30).ok());
    QVERIFY(executor.run(RunOptions{.max_blocks = 1}));
    QCOMPARE(device->stats().idle, std::uint64_t(30));

    // What the device emitted: the last delivered sample, then zeros (never that sample again), then the next block
    auto emitted = monitor->acquire(180, 0ns);
    QVERIFY(emitted);
    QCOMPARE(emitted->sampleCount(), std::size_t(180));
    std::vector<double> values;
    values.reserve(emitted->sampleCount());
    for (std::size_t p = 0; p < emitted->partCount(); ++p) {
        for (std::size_t s = 0; s < emitted->part(p).samples; ++s) {
            double value = 0.0;
            std::memcpy(&value, emitted->part(p).at(0, s), sizeof(value));
            values.push_back(value);
        }
    }
    QCOMPARE(values[99], 100.0);
    QVERIFY(std::all_of(values.begin() + 100, values.begin() + 130, [](double value) { return value == 0.0; }));
    QCOMPARE(values[130], 101.0);
    QVERIFY(monitor->release(*emitted).ok());
}

//=============================================================================================================

void TestEngineSafety::acceptance_faultSilencesWithinOneBlock()
{
    Replay r = replay(false);
    r.cause->fail_at = 3;
    const auto compiled = CompiledGraph::compile(r.graph);
    QVERIFY2(compiled, compiled ? "" : compiled.error().message.c_str());
    CompiledGraph& graph = **compiled;
    run(*compiled, 6);

    // The output is silent in the block of the fault and stays silent, though the node recovers at once
    for (std::uint64_t block = 0; block < 3; ++block) {
        QVERIFY(r.output->peak(block) > 0.0);
    }
    for (std::uint64_t block = 3; block < 6; ++block) {
        QCOMPARE(r.output->peak(block), 0.0);
    }
    // The branch that does not reach a person goes on; the failed block is zero there, as for every failed node
    QCOMPARE(r.display->peak(3), 0.0);
    QVERIFY(r.display->peak(4) > 0.0 && r.display->peak(5) > 0.0);
    QVERIFY(graph.in_incident("out"));
    QVERIFY(!graph.in_incident("display"));

    const std::vector<ExecutionEvent> incidents = events_of(graph.take_events(), ExecutionEventKind::IncidentFault);
    QCOMPARE(incidents.size(), std::size_t(1));
    QCOMPARE(static_cast<std::int64_t>(incidents.front().node), index_in(graph, "out"));
    QCOMPARE(incidents.front().value, index_in(graph, "cause"));
    QCOMPARE(incidents.front().block, std::uint64_t(3));
    QVERIFY(to_string(ExecutionEventKind::IncidentFault) == "IncidentFault");

    // Only the explicit command resumes it, from the next block on
    QCOMPARE(graph.resume_person_outputs(), std::size_t(1));
    QCOMPARE(graph.resume_person_outputs(), std::size_t(0));
    QVERIFY(!graph.in_incident("out"));
    run(*compiled, 2);
    QVERIFY(r.output->peak(6) > 0.0 && r.output->peak(7) > 0.0);
    QCOMPARE(events_of(graph.take_events(), ExecutionEventKind::Resumed).size(), std::size_t(1));
}

//=============================================================================================================

void TestEngineSafety::acceptance_faultSilencesOnLanes()
{
    Replay r = replay(false);
    r.cause->fail_at = 2;
    CompileOptions options;
    options.pool = std::make_shared<ThreadPool>(2);
    const auto compiled = CompiledGraph::compile(r.graph, options);
    QVERIFY(compiled);
    QVERIFY((*compiled)->lanes() > 1);
    run(*compiled, 4);
    QVERIFY(r.output->peak(1) > 0.0);
    QCOMPARE(r.output->peak(2), 0.0);
    QCOMPARE(r.output->peak(3), 0.0);
    QVERIFY(r.display->peak(3) > 0.0);
    QCOMPARE(events_of((*compiled)->take_events(), ExecutionEventKind::IncidentFault).size(), std::size_t(1));
}

//=============================================================================================================

void TestEngineSafety::acceptance_lateLaneSilencesWithoutSleeping()
{
    // Two nodes side by side compute far past the block's deadline in block 2, so the thread that runs the graph
    // waits for a lane on a worker (RealtimeSanitizer reports it if it sleeps or yields); the one that feeds the
    // output to a person puts it in a deadline incident within the block, although neither has a budget of its own
    Replay r = replay(false);
    auto rival = node({});
    r.graph.add("rival", rival).connect("chain", "rival");
    for (const std::shared_ptr<TestNode>& slow : {r.cause, rival}) {
        slow->slow_at = 2;
        slow->slow = 300ms;
    }
    CompileOptions options;
    options.pool = std::make_shared<ThreadPool>(2);
    const auto compiled = CompiledGraph::compile(r.graph, options);
    QVERIFY(compiled);
    QCOMPARE((*compiled)->lanes(), std::size_t(2));
    BlockExecutor executor(*compiled);
    RunOptions run;
    run.max_blocks = 4;
    run.block_budget = 100ms;
    const auto stats = executor.run(run);
    QVERIFY(stats);
    QCOMPARE(stats->blocks, std::uint64_t(4));
    QVERIFY(stats->overloads >= 1);
    QVERIFY(r.output->peak(1) > 0.0);
    QCOMPARE(r.output->peak(2), 0.0);
    QCOMPARE(r.output->peak(3), 0.0);
    QVERIFY(r.display->peak(2) > 0.0);
    const std::vector<ExecutionEvent> incidents = events_of((*compiled)->take_events(), ExecutionEventKind::IncidentDeadline);
    QCOMPARE(incidents.size(), std::size_t(1));
    QCOMPARE(incidents.front().block, std::uint64_t(2));
    QCOMPARE(incidents.front().value, index_in(**compiled, "cause"));
}

//=============================================================================================================

void TestEngineSafety::acceptance_missedDeadlineSilencesWithinOneBlock()
{
    Replay r = replay(false);
    r.cause->slow_at = 2;
    r.cause->slow = 250ms;
    r.graph.set_policy("cause", NodePolicy{.budget = 100ms});
    const auto compiled = CompiledGraph::compile(r.graph);
    QVERIFY(compiled);
    run(*compiled, 4);
    QVERIFY(r.output->peak(1) > 0.0);
    QCOMPARE(r.output->peak(2), 0.0);
    QCOMPARE(r.output->peak(3), 0.0);
    // The display is no output to a person: it still shows the late block
    QVERIFY(r.display->peak(2) > 0.0);
    const std::vector<ExecutionEvent> incidents = events_of((*compiled)->take_events(), ExecutionEventKind::IncidentDeadline);
    QCOMPARE(incidents.size(), std::size_t(1));
    QCOMPARE(incidents.front().block, std::uint64_t(2));
    QCOMPARE(incidents.front().value, index_in(**compiled, "cause"));
}

//=============================================================================================================

void TestEngineSafety::acceptance_lowConfidenceSilencesWithinOneBlock()
{
    for (const double low : {0.2, std::numeric_limits<double>::quiet_NaN()}) {
        Replay r = replay(true);
        r.cause->low_at = 3;
        r.cause->low_value = low;
        r.graph.set_policy("cause", NodePolicy{.confidence_threshold = 0.5});
        const auto compiled = CompiledGraph::compile(r.graph);
        QVERIFY2(compiled, compiled ? "" : compiled.error().message.c_str());
        run(*compiled, 5);
        QVERIFY(r.output->peak(2) > 0.0);
        QCOMPARE(r.output->peak(3), 0.0);
        QCOMPARE(r.output->peak(4), 0.0);
        QVERIFY(r.display->peak(3) > 0.0);
        const std::vector<ExecutionEvent> incidents = events_of((*compiled)->take_events(), ExecutionEventKind::IncidentConfidence);
        QCOMPARE(incidents.size(), std::size_t(1));
        QCOMPARE(incidents.front().block, std::uint64_t(3));
        QCOMPARE(incidents.front().value, index_in(**compiled, "cause"));
    }

    // Without a threshold the confidence silences nothing
    Replay r = replay(true);
    r.cause->low_at = 1;
    const auto compiled = CompiledGraph::compile(r.graph);
    QVERIFY(compiled);
    run(*compiled, 3);
    QVERIFY(r.output->peak(1) > 0.0 && r.output->peak(2) > 0.0);
}

//=============================================================================================================

void TestEngineSafety::silenceReturnsWhileItsCausePersists()
{
    // The watchdog bypasses the node after its first overrun: the output goes silent again after a resume
    NodeGraph graph;
    auto bypassed = node({});
    bypassed->slow_at = 1;
    bypassed->slow = 250ms;
    auto feedback = node(person_role(PersonOutput::Sensory));
    graph.add("source", ramp(1000)).add("gain", bypassed).add("feedback", feedback);
    graph.connect("source", "gain").connect("gain", "feedback");
    graph.set_policy("gain", NodePolicy{.budget = 100ms, .overrun_limit = 1, .overrun = OverrunAction::Bypass});
    const auto compiled = CompiledGraph::compile(graph);
    QVERIFY(compiled);
    run(*compiled, 3);
    QCOMPARE((*compiled)->node_stats("gain").state, NodeState::Bypassed);
    QVERIFY(feedback->peak(0) > 0.0);
    QCOMPARE(feedback->peak(1), 0.0);
    QCOMPARE(feedback->peak(2), 0.0);
    QCOMPARE((*compiled)->resume_person_outputs(), std::size_t(1));
    run(*compiled, 1);
    QCOMPARE(feedback->peak(3), 0.0);
    QVERIFY((*compiled)->in_incident("feedback"));
    const std::vector<ExecutionEvent> events = (*compiled)->take_events();
    QCOMPARE(events_of(events, ExecutionEventKind::IncidentDeadline).size(), std::size_t(2));
    QCOMPARE(events_of(events, ExecutionEventKind::Bypassed).size(), std::size_t(1));
}

//=============================================================================================================

void TestEngineSafety::swapKeepsOutputsSilent()
{
    auto source = ramp(1000);
    auto feedback = node(person_role(PersonOutput::Sensory));
    auto faulty = node({});
    faulty->fail_at = 0;
    NodeGraph first;
    first.add("source", source).add("gain", faulty).add("feedback", feedback);
    first.connect("source", "gain").connect("gain", "feedback");
    NodeGraph second;
    second.add("source", source).add("gain", node({})).add("feedback", feedback);
    second.connect("source", "gain").connect("gain", "feedback");
    const auto before = CompiledGraph::compile(first);
    QVERIFY(before);
    BlockExecutor executor(*before);
    QVERIFY(executor.run(RunOptions{.max_blocks = 1}));
    QVERIFY((*before)->in_incident("feedback"));

    // The new graph shares the output: the swap does not resume it, only the command does
    const auto after = CompiledGraph::compile(second, CompileOptions{.running = before->get()});
    QVERIFY(after);
    QVERIFY(executor.swap(*after));
    QVERIFY((*after)->in_incident("feedback"));
    QVERIFY(executor.run(RunOptions{.max_blocks = 1}));
    QCOMPARE(feedback->peak(1), 0.0);
    QCOMPARE(executor.graph()->resume_person_outputs(), std::size_t(1));
    QVERIFY(executor.run(RunOptions{.max_blocks = 1}));
    QVERIFY(feedback->peak(2) > 0.0);
}

//=============================================================================================================

void TestEngineSafety::amplitudeLimitClamps()
{
    NodeGraph graph;
    auto feedback = node(person_role(PersonOutput::Sensory));
    auto display = node(person_role(PersonOutput::None));
    graph.add("source", ramp(1000)).add("feedback", feedback).add("display", display);
    graph.connect("source", "feedback").connect("source", "display");
    NodePolicy policy;
    policy.output.limit.amplitude = 50.0;
    graph.set_policy("feedback", policy);
    const auto compiled = CompiledGraph::compile(graph);
    QVERIFY(compiled);
    run(*compiled, 3);
    // The output receives its input clamped; the other readers of the same buffer see it unchanged
    QCOMPARE(feedback->peak(0), 50.0);
    QCOMPARE(feedback->first(0), 1.0);
    QCOMPARE(feedback->peak(2), 50.0);
    QCOMPARE(display->peak(0), 100.0);
    QCOMPARE(display->peak(2), 300.0);
    QVERIFY(!(*compiled)->in_incident("feedback"));
    // A run of clamped blocks is reported once, with the samples clamped in its first block
    const std::vector<ExecutionEvent> clamped = events_of((*compiled)->take_events(), ExecutionEventKind::Clamped);
    QCOMPARE(clamped.size(), std::size_t(1));
    QCOMPARE(clamped.front().value, std::int64_t(50));
    QCOMPARE(static_cast<std::int64_t>(clamped.front().node), index_in(**compiled, "feedback"));
}

//=============================================================================================================

void TestEngineSafety::energyLimitSilencesWithinOneBlock()
{
    // One channel of ones at 1 kHz: 1 mJ per sample (unit^2 s); a cap of 0.35 over 500 ms is exceeded at sample 350
    NodeGraph graph;
    auto feedback = node(person_role(PersonOutput::Sensory));
    graph.add("source", std::make_shared<RecordingSource>(MatrixXd::Ones(1, 2000), nullptr, 1000.0)).add("feedback", feedback);
    graph.connect("source", "feedback");
    NodePolicy policy;
    policy.output.limit = OutputLimit{.energy = 0.35, .window = 500ms};
    graph.set_policy("feedback", policy);
    const auto compiled = CompiledGraph::compile(graph);
    QVERIFY2(compiled, compiled ? "" : compiled.error().message.c_str());
    run(*compiled, 6);
    for (std::uint64_t block = 0; block < 3; ++block) {
        QCOMPARE(feedback->peak(block), 1.0);
    }
    // The block that would exceed the cap is withheld, and the output stays silent
    for (std::uint64_t block = 3; block < 6; ++block) {
        QCOMPARE(feedback->peak(block), 0.0);
    }
    std::vector<ExecutionEvent> events = (*compiled)->take_events();
    std::vector<ExecutionEvent> limited = events_of(events, ExecutionEventKind::IncidentLimit);
    QCOMPARE(limited.size(), std::size_t(1));
    QCOMPARE(limited.front().block, std::uint64_t(3));
    QCOMPARE(events_of(events, ExecutionEventKind::ReactionTaken).front().value, static_cast<std::int64_t>(SafetyReaction::Silence));

    // Resumed, it delivers while the window holds what it received, and the window catches the fourth block again
    QCOMPARE((*compiled)->resume_person_outputs(), std::size_t(1));
    run(*compiled, 4);
    QCOMPARE(feedback->peak(6), 1.0);
    QCOMPARE(feedback->peak(7), 1.0);
    QCOMPARE(feedback->peak(8), 1.0);
    QCOMPARE(feedback->peak(9), 0.0);
    limited = events_of((*compiled)->take_events(), ExecutionEventKind::IncidentLimit);
    QCOMPARE(limited.size(), std::size_t(1));
    QCOMPARE(limited.front().block, std::uint64_t(9));
}

//=============================================================================================================

void TestEngineSafety::outputSafetyNeedsAnOutputToAPerson()
{
    const auto compile_with = [](NodePolicy policy, SafetyPolicy safety = {}) {
        NodeGraph graph;
        graph.add("source", ramp(1000)).add("gain", node({})).add("feedback", node(person_role(PersonOutput::Sensory)));
        graph.connect("source", "gain").connect("gain", "feedback");
        graph.set_policy("gain", policy);
        CompileOptions options;
        options.safety = safety;
        return CompiledGraph::compile(graph, options);
    };
    NodePolicy hold;
    hold.output.on_fault = SafetyReaction::Hold;
    QCOMPARE(compile_with(hold).error().code, EngineErrorCode::InvalidParameter);
    NodePolicy negative;
    negative.output.limit.amplitude = -1.0;
    QCOMPARE(compile_with(negative).error().code, EngineErrorCode::InvalidParameter);
    NodePolicy windowless;
    windowless.output.limit.energy = 1.0;
    QCOMPARE(compile_with(windowless).error().code, EngineErrorCode::InvalidParameter);

    // A reaction by handler needs the application's handler
    NodeGraph graph;
    graph.add("source", ramp(1000)).add("feedback", node(person_role(PersonOutput::Sensory)));
    graph.connect("source", "feedback");
    NodePolicy handled;
    handled.output.on_deadline = SafetyReaction::Handler;
    graph.set_policy("feedback", handled);
    QCOMPARE(CompiledGraph::compile(graph).error().code, EngineErrorCode::InvalidParameter);
}

//=============================================================================================================

void TestEngineSafety::reactionsHoldAndContinue()
{
    for (const SafetyReaction reaction : {SafetyReaction::Hold, SafetyReaction::Continue}) {
        NodeGraph graph;
        auto cause = node({});
        cause->fail_at = 2;
        auto feedback = node(person_role(PersonOutput::Sensory));
        graph.add("source", ramp(1000)).add("cause", cause).add("feedback", feedback);
        graph.connect("source", "cause").connect("cause", "feedback");
        NodePolicy policy;
        policy.output.on_fault = reaction;
        graph.set_policy("feedback", policy);
        const auto compiled = CompiledGraph::compile(graph);
        QVERIFY(compiled);
        run(*compiled, 4);
        QVERIFY((*compiled)->in_incident("feedback"));
        if (reaction == SafetyReaction::Hold) {
            // The last value it received, 200, held through the incident
            QCOMPARE(feedback->first(2), 200.0);
            QCOMPARE(feedback->peak(2), 200.0);
            QCOMPARE(feedback->first(3), 200.0);
            QCOMPARE(feedback->peak(3), 200.0);
        } else {
            // What it reads: the failed block is zero (as for every failed node), the next one its signal
            QCOMPARE(feedback->peak(2), 0.0);
            QCOMPARE(feedback->first(3), 301.0);
        }
        const std::vector<ExecutionEvent> events = (*compiled)->take_events();
        QCOMPARE(events_of(events, ExecutionEventKind::IncidentFault).size(), std::size_t(1));
        const std::vector<ExecutionEvent> reactions = events_of(events, ExecutionEventKind::ReactionTaken);
        QCOMPARE(reactions.size(), std::size_t(1));
        QCOMPARE(reactions.front().value, static_cast<std::int64_t>(reaction));
    }
    QVERIFY(to_string(SafetyReaction::Hold) == "Hold");
}

//=============================================================================================================

namespace
{

/** What the test's safety handler saw. */
struct HandlerLog
{
    int calls = 0;
    SafetyIncident last{};
};

/** Writes 7 into the output during an incident, as an application's ramp would; allocation-free. */
void write_seven(void* context, const SafetyIncident& incident, std::span<const BlockWriteView> inputs) noexcept MNE_NONBLOCKING
{
    auto* log = static_cast<HandlerLog*>(context);
    ++log->calls;
    log->last = incident;
    for (const BlockWriteView& input : inputs) {
        input.data().setConstant(7.0);
    }
}

} // namespace

void TestEngineSafety::reactionHandlerWritesTheOutput()
{
    NodeGraph graph;
    auto cause = node({});
    cause->fail_at = 2;
    auto feedback = node(person_role(PersonOutput::Sensory));
    graph.add("source", ramp(1000)).add("cause", cause).add("feedback", feedback);
    graph.connect("source", "cause").connect("cause", "feedback");
    NodePolicy policy;
    policy.output.on_fault = SafetyReaction::Handler;
    graph.set_policy("feedback", policy);
    HandlerLog log;
    CompileOptions options;
    options.safety.handler = &write_seven;
    options.safety.handler_context = &log;
    const auto compiled = CompiledGraph::compile(graph, options);
    QVERIFY2(compiled, compiled ? "" : compiled.error().message.c_str());
    run(*compiled, 4);
    QVERIFY(feedback->peak(1) > 7.0);
    QCOMPARE(feedback->peak(2), 7.0);
    QCOMPARE(feedback->first(3), 7.0);
    QCOMPARE(log.calls, 2);
    QCOMPARE(log.last.cause, ExecutionEventKind::IncidentFault);
    QCOMPARE(static_cast<std::int64_t>(log.last.node), index_in(**compiled, "cause"));
    QCOMPARE(static_cast<std::int64_t>(log.last.output), index_in(**compiled, "feedback"));
    QCOMPARE(log.last.block, std::uint64_t(3));
}

//=============================================================================================================

void TestEngineSafety::automaticResumeWhenTheCauseClears()
{
    // A model below its threshold for two blocks: the output is silent for those, and resumes by itself after
    Replay r = replay(true);
    r.cause->low_at = 2;
    r.cause->low_count = 2;
    r.graph.set_policy("cause", NodePolicy{.confidence_threshold = 0.5});
    NodePolicy automatic;
    automatic.output.resume = ResumeMode::Automatic;
    r.graph.set_policy("out", automatic);
    const auto compiled = CompiledGraph::compile(r.graph);
    QVERIFY(compiled);
    run(*compiled, 6);
    QVERIFY(r.output->peak(1) > 0.0);
    QCOMPARE(r.output->peak(2), 0.0);
    QCOMPARE(r.output->peak(3), 0.0);
    QVERIFY(r.output->peak(4) > 0.0 && r.output->peak(5) > 0.0);
    QVERIFY(!(*compiled)->in_incident("out"));
    const std::vector<ExecutionEvent> events = (*compiled)->take_events();
    QCOMPARE(events_of(events, ExecutionEventKind::IncidentConfidence).size(), std::size_t(1));
    const std::vector<ExecutionEvent> resumed = events_of(events, ExecutionEventKind::Resumed);
    QCOMPARE(resumed.size(), std::size_t(1));
    QCOMPARE(resumed.front().block, std::uint64_t(4));
    QCOMPARE(resumed.front().value, static_cast<std::int64_t>(ResumeMode::Automatic));
}

//=============================================================================================================

void TestEngineSafety::safetySettingsRoundTripThroughSetups()
{
    NodePolicy policy;
    policy.output = OutputSafety{.limit = {.amplitude = 2.0, .energy = 0.5, .window = 500ms},
                                 .on_fault = SafetyReaction::Hold,
                                 .on_deadline = SafetyReaction::Continue,
                                 .on_confidence = SafetyReaction::Handler,
                                 .on_limit = SafetyReaction::Silence,
                                 .resume = ResumeMode::Automatic,
                                 .hold_on_underrun = true};
    const JSONObject json = node_policy_to_json(policy);
    QCOMPARE(json["on_fault"].to_std_string(), std::string("hold"));
    QCOMPARE(json["energy_window_ms"].to_double(), 500.0);
    QVERIFY(!json.contains("on_limit"));
    const auto back = node_policy_from_json(json);
    QVERIFY(back);
    QVERIFY(*back == policy);
    QVERIFY(node_policy_to_json(NodePolicy{}).empty());
    QCOMPARE(node_policy_from_json(JSONObject{{"on_fault", "ignore"}}).error().code, EngineErrorCode::InvalidParameter);
    QCOMPARE(node_policy_from_json(JSONObject{{"resume", "sometimes"}}).error().code, EngineErrorCode::InvalidParameter);
    QCOMPARE(node_policy_from_json(JSONObject{{"amplitude_limit", -1.0}}).error().code, EngineErrorCode::InvalidParameter);

    const SafetyPolicy refuse{.model_to_stimulation = ModelStimulationRule::Refuse};
    QVERIFY(*safety_policy_from_json(safety_policy_to_json(refuse)) == refuse);
    QVERIFY(safety_policy_to_json(SafetyPolicy{}).empty());
    QCOMPARE(safety_policy_from_json(JSONObject{{"model_to_stimulation", "maybe"}}).error().code, EngineErrorCode::InvalidParameter);

    // A setup document carries both, so an audit sees every change of a default
    EngineSetup setup;
    setup.name = "neurofeedback";
    setup.safety = safety_policy_to_json(refuse);
    setup.policies.insert("feedback", json);
    const JSONObject document = setup.to_json();
    const EngineSetup read = EngineSetup::from_json(document);
    QCOMPARE(read.safety, setup.safety);
    QCOMPARE(read.policies, setup.policies);
    QCOMPARE(read.to_json(), document);
    QVERIFY(!EngineSetup{}.to_json().contains("safety"));

    // The engine reads the safety policy of a setup and refuses one it does not know
    EngineSetup unknown;
    unknown.name = "unknown";
    SetupSource source;
    source.id = "source";
    source.type = "recording_source";
    source.attributes = JSONObject{{"path", m_path}};
    unknown.sources.push_back(source);
    unknown.safety = JSONObject{{"model_to_stimulation", "maybe"}};
    const auto loaded = Engine().load_setup(unknown);
    QVERIFY(!loaded);
    QCOMPARE(loaded.error().code, EngineErrorCode::InvalidParameter);

    // A declared hold on underrun is reported when the graph is compiled
    NodeGraph graph;
    graph.add("source", ramp(1000)).add("speaker", node(person_role(PersonOutput::Sensory)));
    graph.connect("source", "speaker");
    NodePolicy holding;
    holding.output.hold_on_underrun = true;
    graph.set_policy("speaker", holding);
    const auto compiled = CompiledGraph::compile(graph);
    QVERIFY(compiled);
    const std::vector<ExecutionEvent> declared = events_of((*compiled)->take_events(), ExecutionEventKind::HoldDeclared);
    QCOMPARE(declared.size(), std::size_t(1));
    QCOMPARE(static_cast<std::int64_t>(declared.front().node), index_in(**compiled, "speaker"));
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestEngineSafety)

#include "test_engine_safety.moc"
