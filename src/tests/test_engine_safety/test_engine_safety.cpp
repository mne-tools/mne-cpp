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
 * A compiled graph rejects every path from a model node to a stimulation output; outputs to a person underrun to
 * zero; an output to a person goes silent in the block in which a node it reads from fails, misses its budget or is
 * a model whose confidence falls below its threshold, stays silent until it is resumed by command, and every such
 * action is reported as an ExecutionEvent. The faults are injected into a replay of the sample recording.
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
#include <mne/engine/execution_event.h>
#include <mne/engine/node.h>
#include <mne/engine/node_policy.h>
#include <mne/engine/nodes/recording_source.h>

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
 * its first input per call. It fails call fail_at, spins for slow in call slow_at, and reports the confidence
 * low_value in call low_at.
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
            outputs.push_back(confidence != 0 ? SignalInfo{.channels = 1, .sfreq = inputs.front().sfreq} : inputs.front());
        }
        return outputs;
    }

    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override
    {
        const std::uint64_t call = m_calls++;
        if (call < kMaxBlocks) {
            m_peaks[call] = peak_of(inputs.front());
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
            const double confidence = call == low_at ? low_value : 0.9;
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

    std::uint64_t fail_at = kNever;   /**< Call that fails. */
    std::uint64_t slow_at = kNever;   /**< Call that spins for slow. */
    std::chrono::nanoseconds slow{0}; /**< How long. */
    std::uint64_t low_at = kNever;    /**< Call that reports low_value as its confidence. */
    double low_value = 0.2;           /**< The low confidence. */

private:
    Role m_role;
    std::vector<std::uint8_t> m_isConfidence;
    std::vector<double> m_peaks;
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
    void modelToStimulationIsRejected();
    void modelReachesPersonThroughTheSenses();
    void personOutputsAreEssential();
    void confidencePortsAndThresholdsAreChecked();
    void personOutputStreamsUnderrunToZero();
    void acceptance_faultSilencesWithinOneBlock();
    void acceptance_faultSilencesOnLanes();
    void acceptance_missedDeadlineSilencesWithinOneBlock();
    void acceptance_lowConfidenceSilencesWithinOneBlock();
    void silenceReturnsWhileItsCausePersists();
    void swapKeepsOutputsSilent();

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

void TestEngineSafety::modelToStimulationIsRejected()
{
    // Through another node
    NodeGraph through;
    through.add("source", ramp(1000)).add("decoder", node(model_role())).add("gain", node({})).add("tacs", node(person_role(PersonOutput::Stimulation)));
    through.connect("source", "decoder").connect("decoder", "out", "gain", "in").connect("gain", "tacs");
    auto rejected = CompiledGraph::compile(through);
    QVERIFY(!rejected);
    QCOMPARE(rejected.error().code, EngineErrorCode::InvalidGraph);
    QVERIFY2(rejected.error().message.find("model node 'decoder' reaches the stimulation output 'tacs' (decoder -> gain -> tacs)") != std::string::npos,
             rejected.error().message.c_str());

    // Directly, from its confidence
    NodeGraph direct;
    direct.add("source", ramp(1000)).add("decoder", node(model_role())).add("tms", node(person_role(PersonOutput::Stimulation)));
    direct.connect("source", "decoder").connect("decoder", "confidence", "tms", "in");
    rejected = CompiledGraph::compile(direct);
    QVERIFY(!rejected);
    QVERIFY(rejected.error().message.find("(decoder -> tms)") != std::string::npos);

    // Through the second input of a node that also reads the source
    NodeGraph mixed;
    mixed.add("source", ramp(1000)).add("decoder", node(model_role())).add("mix", node({.inputs = {"a", "b"}})).add("dbs", node(person_role(PersonOutput::Stimulation)));
    mixed.connect("source", {}, "mix", "a").connect("source", "decoder").connect("decoder", "out", "mix", "b").connect("mix", "dbs");
    rejected = CompiledGraph::compile(mixed);
    QVERIFY(!rejected);
    QVERIFY(rejected.error().message.find("(decoder -> mix -> dbs)") != std::string::npos);

    // A model that stimulates by itself
    NodeGraph itself;
    Role stimulatingModel = model_role();
    stimulatingModel.person = PersonOutput::Stimulation;
    itself.add("source", ramp(1000)).add("closed_loop", node(stimulatingModel)).add("display", node(person_role(PersonOutput::None)));
    itself.connect("source", "closed_loop").connect("closed_loop", "out", "display", "in");
    rejected = CompiledGraph::compile(itself);
    QVERIFY(!rejected);
    QVERIFY(rejected.error().message.find("(closed_loop)") != std::string::npos);

    // Stimulation without a model compiles
    NodeGraph protocol;
    protocol.add("source", ramp(1000)).add("gain", node({})).add("tacs", node(person_role(PersonOutput::Stimulation)));
    protocol.connect("source", "gain").connect("gain", "tacs");
    const auto compiled = CompiledGraph::compile(protocol);
    QVERIFY2(compiled, compiled ? "" : compiled.error().message.c_str());
    QVERIFY((*compiled)->person_outputs() == StringList{"tacs"});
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
    QVERIFY(!(*compiled)->silenced("feedback"));
    QVERIFY(!(*compiled)->silenced("decoder"));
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
    QVERIFY((*compiled)->silenced("feedback"));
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
    QVERIFY(graph.silenced("out"));
    QVERIFY(!graph.silenced("display"));

    const std::vector<ExecutionEvent> silenced = events_of(graph.take_events(), ExecutionEventKind::SilencedByFault);
    QCOMPARE(silenced.size(), std::size_t(1));
    QCOMPARE(static_cast<std::int64_t>(silenced.front().node), index_in(graph, "out"));
    QCOMPARE(silenced.front().value, index_in(graph, "cause"));
    QCOMPARE(silenced.front().block, std::uint64_t(3));
    QVERIFY(to_string(ExecutionEventKind::SilencedByFault) == "SilencedByFault");

    // Only the explicit command resumes it, from the next block on
    QCOMPARE(graph.resume_person_outputs(), std::size_t(1));
    QCOMPARE(graph.resume_person_outputs(), std::size_t(0));
    QVERIFY(!graph.silenced("out"));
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
    QCOMPARE(events_of((*compiled)->take_events(), ExecutionEventKind::SilencedByFault).size(), std::size_t(1));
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
    const std::vector<ExecutionEvent> silenced = events_of((*compiled)->take_events(), ExecutionEventKind::SilencedByDeadline);
    QCOMPARE(silenced.size(), std::size_t(1));
    QCOMPARE(silenced.front().block, std::uint64_t(2));
    QCOMPARE(silenced.front().value, index_in(**compiled, "cause"));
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
        const std::vector<ExecutionEvent> silenced = events_of((*compiled)->take_events(), ExecutionEventKind::SilencedByConfidence);
        QCOMPARE(silenced.size(), std::size_t(1));
        QCOMPARE(silenced.front().block, std::uint64_t(3));
        QCOMPARE(silenced.front().value, index_in(**compiled, "cause"));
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
    QVERIFY((*compiled)->silenced("feedback"));
    const std::vector<ExecutionEvent> events = (*compiled)->take_events();
    QCOMPARE(events_of(events, ExecutionEventKind::SilencedByDeadline).size(), std::size_t(2));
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
    QVERIFY((*before)->silenced("feedback"));

    // The new graph shares the output: the swap does not resume it, only the command does
    const auto after = CompiledGraph::compile(second, CompileOptions{.running = before->get()});
    QVERIFY(after);
    QVERIFY(executor.swap(*after));
    QVERIFY((*after)->silenced("feedback"));
    QVERIFY(executor.run(RunOptions{.max_blocks = 1}));
    QCOMPARE(feedback->peak(1), 0.0);
    QCOMPARE(executor.graph()->resume_person_outputs(), std::size_t(1));
    QVERIFY(executor.run(RunOptions{.max_blocks = 1}));
    QVERIFY(feedback->peak(2) > 0.0);
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestEngineSafety)

#include "test_engine_safety.moc"
