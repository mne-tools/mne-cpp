//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_engine_latency.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests the timing of compiled graphs, TriggerOutput, and the end-to-end latency of replay -> filter -> trigger.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/acquisition_device.h>
#include <mne/acq/output_capture.h>
#include <mne/acq/sample_convert.h>
#include <mne/acq/sample_stream.h>
#include <mne/acq/stream_reader.h>
#include <mne/base/thread_pool.h>
#include <mne/engine/block_executor.h>
#include <mne/engine/compiled_graph.h>
#include <mne/engine/node_parameter.h>
#include <mne/engine/node_policy.h>
#include <mne/engine/nodes/filter_stream.h>
#include <mne/engine/nodes/recording_source.h>
#include <mne/engine/nodes/stream_source.h>
#include <mne/engine/nodes/trigger_output.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <memory>
#include <thread>
#include <variant>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;
using namespace std::chrono_literals;

namespace
{

constexpr double kSfreq = 1000.0;

/** Two rows: a ramp, and a stimulus row with pulses of three samples of 1 at @p onsets. */
std::shared_ptr<RecordingSource> stimulus(Index samples, const std::vector<Index>& onsets)
{
    MatrixXd data = MatrixXd::Zero(2, samples);
    for (Index t = 0; t < samples; ++t) {
        data(0, t) = static_cast<double>(t);
    }
    for (const Index onset : onsets) {
        data.block(1, onset, 1, 3).setOnes();
    }
    return std::make_shared<RecordingSource>(std::move(data), nullptr, kSfreq);
}

/** An output stream of one trigger line at 1 kHz, recorded back. */
OutputCapture trigger_line(std::size_t capacity = 1024)
{
    StreamInfo info;
    info.name = "trigger_out";
    info.direction = StreamDirection::Output;
    info.format = SampleFormat::Float32;
    info.sfreq = kSfreq;
    StreamChannelInfo line;
    line.name = "TRG OUT";
    line.kind = StreamChannelKind::TriggerOut;
    info.channels.push_back(line);
    SampleStreamOptions options;
    options.capacitySamples = capacity;
    options.lockMemory = false;
    return std::move(*OutputCapture::create(info, options));
}

/** Rising edges of everything committed so far to a one-channel stream. */
std::vector<std::uint64_t> rising_edges(StreamReader& reader)
{
    std::vector<std::uint64_t> edges;
    bool high = false;
    while (true) {
        auto view = reader.acquire(1, 0ns);
        if (!view) {
            return edges;
        }
        std::vector<float> values(view->sampleCount());
        if (!decode(*view, StridedMatrixRef<float>::columnMajor(values.data(), 1, values.size())).ok()) {
            return edges;
        }
        for (std::size_t i = 0; i < values.size(); ++i) {
            if (values[i] >= 0.5F && !high) {
                edges.push_back(view->firstSample() + i);
            }
            high = values[i] >= 0.5F;
        }
        static_cast<void>(reader.release(*view));
    }
}

/** source -> filter, timed. */
NodeGraph filtered(std::shared_ptr<RecordingSource> source)
{
    NodeGraph graph;
    FilterStream::Settings settings;
    settings.type = IIRFilter::LowPass;
    settings.h_freq = 100.0;
    graph.add("source", std::move(source)).add("filter", std::make_shared<FilterStream>(settings)).connect("source", "filter");
    return graph;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestEngineLatency
 *
 * @brief Tests per-node timing, the trigger output node and the amplifier-to-output latency.
 */
class TestEngineLatency : public QObject
{
    Q_OBJECT

private slots:
    void timingIsOffByDefault();
    void timesEveryNodeAndBlock();
    void timesNodesOnLanes();
    void timesAnIsolatedNode();
    void countsLostTimingRecords();
    void triggerAnswersEveryCrossingAtTheEarliestSample();
    void triggerThresholdChangesLive();
    void triggerCountsPulsesWithoutSpace();
    void triggerRejectsWhatItCannotDrive();
    void endToEndLatencyOnTheSyntheticDevice();
};

//=============================================================================================================

void TestEngineLatency::timingIsOffByDefault()
{
    CompileOptions options;
    auto compiled = CompiledGraph::compile(filtered(stimulus(1000, {})), options);
    QVERIFY(compiled.has_value());
    BlockExecutor executor(*compiled);
    QVERIFY(executor.run().has_value());
    QVERIFY(!(*compiled)->timing());
    QCOMPARE((*compiled)->collect_timing(), std::size_t{0});
    QCOMPARE((*compiled)->node_stats("filter").timing.count, std::uint64_t{0});
    QCOMPARE((*compiled)->block_timing().count, std::uint64_t{0});
    QCOMPARE((*compiled)->node_stats("filter").calls, std::uint64_t{10});
}

//=============================================================================================================

void TestEngineLatency::timesEveryNodeAndBlock()
{
    CompileOptions options;
    options.timing = true;
    auto compiled = CompiledGraph::compile(filtered(stimulus(1000, {})), options);
    QVERIFY(compiled.has_value());
    BlockExecutor executor(*compiled);
    QVERIFY(executor.run().has_value());
    const CompiledGraph& graph = **compiled;
    QVERIFY(graph.timing());
    for (const char* id : {"source", "filter"}) {
        const NodeStats stats = graph.node_stats(id);
        QCOMPARE(stats.timing.count, std::uint64_t{10});
        QCOMPARE(stats.timing.count, stats.calls);
        QVERIFY(stats.timing.p50 <= stats.timing.p99 && stats.timing.p99 <= stats.timing.p999 && stats.timing.p999 <= stats.timing.max);
        QVERIFY(stats.timing.max <= stats.longest + 1us);
    }
    const DurationSummary blocks = graph.block_timing();
    QCOMPARE(blocks.count, std::uint64_t{10});
    QVERIFY(blocks.max >= graph.node_stats("filter").timing.min);
    QCOMPARE(graph.lost_timings(), std::uint64_t{0});
}

//=============================================================================================================

void TestEngineLatency::timesNodesOnLanes()
{
    NodeGraph graph;
    graph.add("source", stimulus(5000, {}));
    for (const char* id : {"a", "b", "c"}) {
        FilterStream::Settings settings;
        graph.add(id, std::make_shared<FilterStream>(settings)).connect("source", id);
    }
    CompileOptions options;
    options.timing = true;
    options.pool = std::make_shared<ThreadPool>(3);
    auto compiled = CompiledGraph::compile(graph, options);
    QVERIFY(compiled.has_value());
    QVERIFY((*compiled)->lanes() > 1);
    BlockExecutor executor(*compiled);
    const EngineExpected<RunStats> run = executor.run();
    QVERIFY(run.has_value());
    QCOMPARE(run->blocks, std::uint64_t{50});
    for (const char* id : {"source", "a", "b", "c"}) {
        QCOMPARE((*compiled)->node_stats(id).timing.count, std::uint64_t{50});
    }
    QCOMPARE((*compiled)->block_timing().count, std::uint64_t{50});
    QCOMPARE((*compiled)->lost_timings(), std::uint64_t{0});
}

//=============================================================================================================

void TestEngineLatency::timesAnIsolatedNode()
{
    NodeGraph graph = filtered(stimulus(1000, {}));
    NodePolicy isolated;
    isolated.isolated = true;
    graph.set_policy("filter", isolated);
    CompileOptions options;
    options.timing = true;
    auto compiled = CompiledGraph::compile(graph, options);
    QVERIFY(compiled.has_value());
    for (int block = 0; block < 10; ++block) {
        QVERIFY((*compiled)->acquire(1s).has_value());
        QVERIFY((*compiled)->process().has_value());
        // Every block is either taken by the isolated thread or dropped because it was still busy
        QTRY_VERIFY_WITH_TIMEOUT((*compiled)->node_stats("filter").calls + (*compiled)->node_stats("filter").dropped == static_cast<std::uint64_t>(block + 1),
                                 2000);
        QTest::qWait(1);
    }
    const std::uint64_t calls = (*compiled)->node_stats("filter").calls;
    QVERIFY(calls >= 1);
    const auto timed = [&compiled] {
        static_cast<void>((*compiled)->collect_timing());
        return (*compiled)->node_stats("filter").timing.count;
    };
    QTRY_COMPARE_WITH_TIMEOUT(timed(), calls, 2000);
}

//=============================================================================================================

void TestEngineLatency::countsLostTimingRecords()
{
    CompileOptions options;
    options.timing = true;
    options.block_size = 1;
    auto compiled = CompiledGraph::compile(filtered(stimulus(5000, {})), options);
    QVERIFY(compiled.has_value());
    for (int block = 0; block < 5000; ++block) {
        QVERIFY((*compiled)->acquire(1s).has_value());
        QVERIFY((*compiled)->process().has_value());
    }
    // One lane ring with two records per block, one block ring; 4096 records each
    QCOMPARE((*compiled)->lost_timings(), std::uint64_t{(10000 - 4096) + (5000 - 4096)});
    QCOMPARE((*compiled)->collect_timing(), std::size_t{2 * 4096});
    QCOMPARE((*compiled)->node_stats("source").timing.count + (*compiled)->node_stats("filter").timing.count, std::uint64_t{4096});
    QCOMPARE((*compiled)->block_timing().count, std::uint64_t{4096});
}

//=============================================================================================================

void TestEngineLatency::triggerAnswersEveryCrossingAtTheEarliestSample()
{
    // A device with an output FIFO of one block: before it hands over block k, it has taken the output up to block k + 2
    constexpr Index kBlock = 10;
    const std::vector<Index> onsets{37, 150, 333, 501, 777};
    OutputCapture line = trigger_line();
    auto captured = line.capture().reader(StreamReader::ReadMode::Lossless);
    QVERIFY(captured.hasValue());
    TriggerOutput::Settings settings;
    settings.channel = 1;
    settings.pulse_samples = 2;
    auto trigger = std::make_shared<TriggerOutput>(line.output(), settings);
    NodeGraph graph;
    graph.add("source", stimulus(1000, onsets)).add("trigger", trigger).connect("source", "trigger");
    CompileOptions options;
    options.block_size = kBlock;
    auto compiled = CompiledGraph::compile(graph, options);
    QVERIFY(compiled.has_value());
    QCOMPARE(trigger->spec().type, std::string("trigger_output"));
    // A trigger line reaches no person: no output-to-a-person safety rules, no incidents
    QCOMPARE(trigger->spec().person_output, PersonOutput::None);
    QVERIFY(!trigger->spec().model);
    QVERIFY((*compiled)->person_outputs().empty());
    for (Index k = 0; k < 100; ++k) {
        QVERIFY(line.play(static_cast<std::size_t>((k + 2) * kBlock) - line.position()).ok());
        QVERIFY((*compiled)->acquire(1s).has_value());
        QVERIFY((*compiled)->process().has_value());
    }
    QVERIFY(line.play(3 * kBlock).ok());
    const std::vector<std::uint64_t> pulses = rising_edges(*captured);
    QCOMPARE(pulses.size(), onsets.size());
    for (std::size_t i = 0; i < onsets.size(); ++i) {
        QCOMPARE(pulses[i], static_cast<std::uint64_t>((onsets[i] / kBlock + 2) * kBlock));
    }
    QCOMPARE(trigger->fired(), static_cast<std::uint64_t>(onsets.size()));
    QCOMPARE(trigger->missed(), std::uint64_t{0});
    QCOMPARE(line.stats().events, static_cast<std::uint64_t>(onsets.size()));
}

//=============================================================================================================

void TestEngineLatency::triggerThresholdChangesLive()
{
    // The threshold rises above the pulses from sample 300 on: only the onsets before it fire
    constexpr Index kBlock = 10;
    OutputCapture line = trigger_line();
    TriggerOutput::Settings settings;
    settings.channel = 1;
    auto trigger = std::make_shared<TriggerOutput>(line.output(), settings);
    QVERIFY(trigger->stage_parameter("event_code", std::int64_t{7}).value() == nullptr); // not prepared: taken at once
    QCOMPARE(trigger->settings().event_code, 7);
    NodeGraph graph;
    graph.add("source", stimulus(1000, {37, 150, 333, 501})).add("trigger", trigger).connect("source", "trigger");
    CompileOptions options;
    options.block_size = kBlock;
    auto compiled = CompiledGraph::compile(graph, options);
    QVERIFY(compiled.has_value());
    QCOMPARE(trigger->parameters().size(), TriggerOutput::parameter_infos().size());
    QVERIFY((*compiled)->set_parameter("trigger", "threshold", 2.0, 300).has_value());
    QVERIFY((*compiled)->set_parameter("trigger", "event_code", std::int64_t{9}).has_value());
    QCOMPARE((*compiled)->set_parameter("trigger", "pulse", 1.0).error().code, EngineErrorCode::InvalidParameter);
    QCOMPARE(std::get<double>(*trigger->parameter("threshold")), 2.0);
    QCOMPARE(std::get<std::int64_t>(*trigger->parameter("event_code")), std::int64_t{9});
    QVERIFY(!trigger->parameter("pulse"));
    for (Index k = 0; k < 100; ++k) {
        QVERIFY(line.play(static_cast<std::size_t>((k + 2) * kBlock) - line.position()).ok());
        QVERIFY((*compiled)->acquire(1s).has_value());
        QVERIFY((*compiled)->process().has_value());
    }
    QCOMPARE(trigger->fired(), std::uint64_t{2});
    const std::vector<ParameterCommit> commits = (*compiled)->retire_parameters();
    QCOMPARE(commits.size(), std::size_t{2});
    QCOMPARE(commits.front().sample, std::uint64_t{300});
}

//=============================================================================================================

void TestEngineLatency::triggerCountsPulsesWithoutSpace()
{
    // A crossing every fourth sample and a device that takes nothing: the ring of 64 samples holds 32 pulses
    std::vector<Index> onsets;
    for (Index t = 4; t < 200; t += 4) {
        onsets.push_back(t);
    }
    MatrixXd data = MatrixXd::Zero(2, 200);
    for (const Index onset : onsets) {
        data(1, onset) = 1.0;
    }
    OutputCapture line = trigger_line(64);
    TriggerOutput::Settings settings;
    settings.channel = 1;
    settings.pulse_samples = 2;
    auto trigger = std::make_shared<TriggerOutput>(line.output(), settings);
    NodeGraph graph;
    graph.add("source", std::make_shared<RecordingSource>(std::move(data), nullptr, kSfreq)).add("trigger", trigger).connect("source", "trigger");
    auto compiled = CompiledGraph::compile(graph, {});
    QVERIFY(compiled.has_value());
    BlockExecutor executor(*compiled);
    QVERIFY(executor.run().has_value());
    QCOMPARE(trigger->fired() + trigger->missed(), static_cast<std::uint64_t>(onsets.size()));
    QCOMPARE(trigger->fired(), std::uint64_t{32});
}

//=============================================================================================================

void TestEngineLatency::triggerRejectsWhatItCannotDrive()
{
    OutputCapture line = trigger_line();
    const auto compile_with = [](const SampleStream& stream, TriggerOutput::Settings settings) {
        NodeGraph graph;
        graph.add("source", stimulus(100, {})).add("trigger", std::make_shared<TriggerOutput>(stream, settings)).connect("source", "trigger");
        return CompiledGraph::compile(graph, {});
    };
    TriggerOutput::Settings settings;
    QCOMPARE(compile_with(line.capture(), settings).error().code, EngineErrorCode::Source);
    settings.pulse_samples = 0;
    QCOMPARE(compile_with(line.output(), settings).error().code, EngineErrorCode::InvalidParameter);
    settings.pulse_samples = 1;
    settings.channel = 5;
    QCOMPARE(compile_with(line.output(), settings).error().code, EngineErrorCode::InvalidParameter);
    settings.channel = -1; // no measurement info: row 0
    const auto first = compile_with(line.output(), settings);
    QVERIFY(first.has_value());
    // The nodes that write one stream share its writer, so a swap may replace the node: a second one prepares too
    QVERIFY(compile_with(line.output(), settings).has_value());
}

//=============================================================================================================

void TestEngineLatency::endToEndLatencyOnTheSyntheticDevice()
{
    // replay -> filter -> trigger on a device whose trigger output is recorded back, paced in real time
    constexpr std::uint64_t kBlock = 10;
    auto device = AcquisitionDevice::open("synthetic://?eeg=2&sfreq=2000&block=10&interval=0.05&seed=3&trigger_out=1");
    QVERIFY(device.hasValue());
    const SampleStream input = device->stream(0);
    const SampleStream output = device->findStream("trigger_out");
    auto events = input.reader(StreamReader::ReadMode::Lossless);
    auto captured = device->findStream("trigger_out_capture").reader(StreamReader::ReadMode::Lossless);
    QVERIFY(events.hasValue() && captured.hasValue());

    StreamSource::Settings sourceSettings;
    sourceSettings.low_latency = true;
    TriggerOutput::Settings triggerSettings;
    triggerSettings.channel = 2; // STI 014
    triggerSettings.pulse_samples = 4;
    auto trigger = std::make_shared<TriggerOutput>(output, triggerSettings);
    NodeGraph graph;
    graph.add("source", std::make_shared<StreamSource>(input, nullptr, sourceSettings))
        .add("filter", std::make_shared<FilterStream>(FilterStream::Settings{}))
        .add("trigger", trigger)
        .connect("source", "filter")
        .connect("filter", "trigger");
    CompileOptions options;
    options.block_size = static_cast<Index>(kBlock);
    options.timing = true;
    auto compiled = CompiledGraph::compile(graph, options);
    QVERIFY2(compiled.has_value(), compiled ? "" : compiled.error().message.c_str());
    BlockExecutor executor(*compiled);
    QVERIFY(device->start().ok());
    RunOptions run;
    run.max_blocks = 200; // 1 s
    const auto stats = executor.run(run);
    std::this_thread::sleep_for(50ms);
    QVERIFY(device->stop().ok());
    QVERIFY(stats.has_value());

    std::vector<std::uint64_t> triggers;
    while (auto view = events->acquire(1, 0ns)) {
        for (std::size_t e = 0; e < view->events().size(); ++e) {
            if (view->events()[e].sample < stats->next_sample) {
                triggers.push_back(view->events()[e].sample);
            }
        }
        static_cast<void>(events->release(*view));
    }
    const std::vector<std::uint64_t> pulses = rising_edges(*captured);
    QVERIFY(triggers.size() >= 15);
    // A pulse the engine could not write in time, or committed after the device had passed it (preempted between
    // choosing the sample and committing it), is missing. How often that happens depends on the machine and its load,
    // so the test only accounts for every trigger; the latency budgets (scripts/quality/latency_budget_policy.json,
    // AcqSoak) bound the misses
    const std::uint64_t dropped = output.stats().lateCommits + trigger->missed();
    QVERIFY(!pulses.empty());
    QCOMPARE(pulses.size() + dropped, triggers.size());
    std::size_t p = 0;
    for (std::size_t t = 0; t < triggers.size() && p < pulses.size(); ++t) {
        const std::uint64_t next = t + 1 < triggers.size() ? triggers[t + 1] : ~std::uint64_t{0};
        if (pulses[p] >= next) {
            continue; // the trigger whose pulse is missing
        }
        // The block has to fill and the device's FIFO holds one block: never faster than one block plus a sample
        QVERIFY2(pulses[p] >= triggers[t] + kBlock + 1, qPrintable(QString("pulse %1 for trigger %2").arg(pulses[p]).arg(triggers[t])));
        ++p;
    }
    QCOMPARE(p, pulses.size());
    QCOMPARE((*compiled)->node_stats("trigger").timing.count, std::uint64_t{200});
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestEngineLatency)
#include "test_engine_latency.moc"
