//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_engine_signal_output.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests of SignalOutput and simulated-audio://, a clocked output stream of mne_acq (T14.5).
 *
 * The device plays exactly what the graph wrote, with zeros where nothing was written (underrun), into a file;
 * a stream without space drops blocks instead of waiting; the node rejects what it cannot play and allocates
 * nothing per block. A real-time graph from synthetic:// to the simulated audio output reports the output
 * jitter of the device clock (p50, p99, p99.9, maximum) and the underruns.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/allocation_counter.h"

#include <mne/acq/acquisition_device.h>
#include <mne/acq/device_control.h>
#include <mne/acq/devices/device_schemes.h>
#include <mne/acq/sample_stream.h>
#include <mne/engine/block_executor.h>
#include <mne/engine/compiled_graph.h>
#include <mne/engine/nodes/recording_source.h>
#include <mne/engine/nodes/signal_output.h>
#include <mne/engine/nodes/stream_source.h>
#include <mne/engine/nodes/trigger_output.h>
#include <mne/engine/node_registry.h>
#include <mne/acq/output_capture.h>
#include <mne/acq/sample_convert.h>
#include <mne/acq/stream_info.h>
#include <mne/acq/stream_reader.h>
#include <mne/base/json.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QTemporaryDir>
#include <QtTest/QtTest>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <variant>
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

/** Two channels at 1 kHz: a ramp and a sine, small enough for float32 to keep them almost exactly. */
MatrixXd test_signal(Index samples)
{
    MatrixXd data(2, samples);
    for (Index t = 0; t < samples; ++t) {
        data(0, t) = 0.25 * static_cast<double>(t % 100) / 100.0;
        data(1, t) = 0.5 * std::sin(2.0 * 3.141592653589793 * 10.0 * static_cast<double>(t) / 1000.0);
    }
    return data;
}

/** The frames of a file the device played into: channels by frames. */
MatrixXd played_frames(const std::string& path, Index channels)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto bytes = static_cast<std::size_t>(file.tellg());
    file.seekg(0);
    std::vector<float> frames(bytes / sizeof(float));
    file.read(reinterpret_cast<char*>(frames.data()), static_cast<std::streamsize>(frames.size() * sizeof(float)));
    const Index count = static_cast<Index>(frames.size()) / channels;
    MatrixXd out(channels, count);
    for (Index t = 0; t < count; ++t) {
        for (Index c = 0; c < channels; ++c) {
            out(c, t) = frames[static_cast<std::size_t>(t * channels + c)];
        }
    }
    return out;
}

double read_number(AcquisitionDevice& device, const char* id)
{
    auto value = device.read(id);
    if (!value) {
        return -1.0;
    }
    if (const auto* number = std::get_if<double>(&*value)) {
        return *number;
    }
    if (const auto* count = std::get_if<std::int64_t>(&*value)) {
        return static_cast<double>(*count);
    }
    return -1.0;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestEngineSignalOutput
 *
 * @brief SignalOutput into simulated-audio://: exact playback, underrun zeros, dropping, jitter.
 */
class TestEngineSignalOutput : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void devicePlaysWhatTheGraphWrote();
    void fullStreamDropsInsteadOfWaiting();
    void rejectsWhatItCannotPlay();
    void realTimeOutputJitter();
    void replacingTheNodeKeepsTheStream();
    void personOutputAndHoldFollowTheStream();
    void registryCreatesOutputNodes();
};

//=============================================================================================================

void TestEngineSignalOutput::initTestCase()
{
    mne_test::install_malloc_hook();
    QVERIFY(register_simulated_audio_scheme().ok());
    QVERIFY(register_simulated_audio_scheme().ok());
}

//=============================================================================================================

void TestEngineSignalOutput::devicePlaysWhatTheGraphWrote()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::string path = dir.filePath("played.f32").toStdString();
    auto device = AcquisitionDevice::open("simulated-audio://" + path + "?channels=2&sfreq=1000&period=8&buffer=4096");
    QVERIFY2(device, device ? "" : device.error().text().c_str());
    SampleStream audio = device->findStream("audio");
    QCOMPARE(audio.direction(), StreamDirection::Output);
    QVERIFY(audio.timebase().domain != 0);

    // The whole signal goes into the ring before the device starts; 40 samples of silence lead
    const MatrixXd data = test_signal(2000);
    auto output = std::make_shared<SignalOutput>(audio, SignalOutput::Settings{.channels = {0, 1}, .gain = 2.0, .output = {.lead_samples = 40}});
    QVERIFY(output->spec().allocation_free);
    NodeGraph graph;
    graph.add("source", std::make_shared<RecordingSource>(data, nullptr, 1000.0)).add("out", output).connect("source", "out");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 100});
    QVERIFY(compiled);
    std::uint64_t allocations = 0;
    bool first = true;
    while ((*compiled)->acquire(0ns)) {
        mne_test::AllocationScope scope;
        const bool processed = (*compiled)->process().has_value();
        if (!first) {
            allocations += scope.stop();
        }
        first = false;
        QVERIFY(processed);
    }
    QCOMPARE(output->written_samples(), std::uint64_t{2000});
    QCOMPARE(output->dropped_samples(), std::uint64_t{0});
    if constexpr (mne_test::kMallocCounted) {
        QCOMPARE(allocations, std::uint64_t{0});
    }

    // The device plays it on its clock and then zeros: 2040 frames of signal and lead, the rest underrun
    QVERIFY(device->start().ok());
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (read_number(*device, "output/periods") * 8 < 2400 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(10ms);
    }
    device->stop();
    const double periods = read_number(*device, "output/periods");
    const double underrun = read_number(*device, "output/underrun_frames");
    QVERIFY(periods * 8 >= 2400);
    QCOMPARE(underrun, periods * 8 - 2040);
    QVERIFY(audio.clock().output);
    QCOMPARE(audio.clock().sfreq, 1000.0);

    const MatrixXd played = played_frames(path, 2);
    QCOMPARE(played.cols(), static_cast<Index>(periods) * 8);
    QVERIFY(played.leftCols(40).isZero(0.0));
    const double error = (played.middleCols(40, 2000) - 2.0 * data).cwiseAbs().maxCoeff();
    qInfo("simulated-audio played %lld frames: 40 lead, 2000 signal (max error %.1e, float32), %.0f underrun", static_cast<long long>(played.cols()),
          error, underrun);
    QVERIFY(error < 1e-6);
    QVERIFY(played.rightCols(played.cols() - 2040).isZero(0.0));
}

//=============================================================================================================

void TestEngineSignalOutput::fullStreamDropsInsteadOfWaiting()
{
    // A device that does not play: the ring of 256 frames fills, then blocks are dropped, never waited for
    auto device = AcquisitionDevice::open("simulated-audio://?channels=1&sfreq=1000&period=8&buffer=256");
    QVERIFY(device);
    auto output = std::make_shared<SignalOutput>(device->findStream("audio"), SignalOutput::Settings{});
    NodeGraph graph;
    graph.add("source", std::make_shared<RecordingSource>(test_signal(1000), nullptr, 1000.0)).add("out", output).connect("source", "out");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 50});
    QVERIFY(compiled);
    const auto start = std::chrono::steady_clock::now();
    QVERIFY(BlockExecutor(*compiled).run());
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    QCOMPARE(output->written_samples() + output->dropped_samples(), std::uint64_t{1000});
    QVERIFY(output->written_samples() <= 256);
    QVERIFY(output->dropped_samples() >= 744);
    QVERIFY(ms < 1000.0);
}

//=============================================================================================================

void TestEngineSignalOutput::rejectsWhatItCannotPlay()
{
    auto device = AcquisitionDevice::open("simulated-audio://?channels=2&sfreq=1000");
    QVERIFY(device);
    SampleStream audio = device->findStream("audio");
    const std::array<SignalInfo, 1> in{{{4, 1000.0, nullptr}}};
    QCOMPARE(SignalOutput(audio, {}).prepare(in, 10).has_value(), true);
    QCOMPARE(SignalOutput(audio, {.channels = {0, 1, 2}}).prepare(in, 10).error().code, EngineErrorCode::InvalidParameter);
    QCOMPARE(SignalOutput(audio, {.channels = {7}}).prepare(in, 10).error().code, EngineErrorCode::ShapeMismatch);
    const std::array<SignalInfo, 1> slow{{{2, 500.0, nullptr}}};
    QCOMPARE(SignalOutput(audio, {}).prepare(slow, 10).error().code, EngineErrorCode::InvalidParameter);
    QCOMPARE(SignalOutput(audio, {}).prepare(std::span<const SignalInfo>(), 10).error().code, EngineErrorCode::ShapeMismatch);
    QCOMPARE(SignalOutput(SampleStream(), {}).prepare(in, 10).error().code, EngineErrorCode::Source);

    // The stream ended with the first node, the last that wrote it: a new node cannot write it any more
    QCOMPARE(SignalOutput(audio, {}).prepare(in, 10).error().code, EngineErrorCode::Source);
    auto fresh = AcquisitionDevice::open("simulated-audio://?channels=2&sfreq=1000");
    QVERIFY(fresh);
    SignalOutput unprepared(fresh->findStream("audio"), {});
    QCOMPARE(unprepared.process({}, {}).error(), EngineErrorCode::NotPrepared);
    QCOMPARE(SignalOutput(fresh->findStream("audio"), {.output = {.lead_samples = -1}}).prepare(in, 10).error().code, EngineErrorCode::InvalidParameter);
}

//=============================================================================================================

void TestEngineSignalOutput::realTimeOutputJitter()
{
    // synthetic:// at 1 kHz in blocks of 10 ms drives a 1 kHz output with periods of 8 ms and a margin of 30 ms
    auto source = StreamSource::open("synthetic://?eeg=2&stim=0&sfreq=1000&block=10&duration=3");
    QVERIFY2(source, source ? "" : source.error().message.c_str());
    // The device clock as a time-constraint (macOS) or SCHED_FIFO (Linux) thread where the system allows it
    const char* uri = "simulated-audio://?channels=2&sfreq=1000&period=8&buffer=1024";
    bool realtime = true;
    auto device = AcquisitionDevice::open(std::string(uri) + "&priority=realtime");
    QVERIFY(device);
    if (!device->start().ok()) {
        realtime = false;
        device = AcquisitionDevice::open(uri);
        QVERIFY(device && device->start().ok());
    }
    auto output = std::make_shared<SignalOutput>(device->findStream("audio"), SignalOutput::Settings{.gain = 1e4, .output = {.lead_samples = 30}});
    NodeGraph graph;
    graph.add("source", *source).add("out", output).connect("source", "out");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 10});
    QVERIFY(compiled);
    QVERIFY(BlockExecutor(*compiled).run());
    device->stop();

    const double periods = read_number(*device, "output/periods");
    const double underrun = read_number(*device, "output/underrun_frames");
    const double p50 = read_number(*device, "output/jitter_p50");
    const double p99 = read_number(*device, "output/jitter_p99");
    const double p999 = read_number(*device, "output/jitter_p999");
    const double worst = read_number(*device, "output/jitter_max");
    qInfo("output jitter of the device clock (%s priority) over %.0f periods of 8 ms: p50 %.1f us, p99 %.1f us, p99.9 %.1f us, max %.1f us",
          realtime ? "realtime" : "normal", periods, p50, p99, p999, worst);
    qInfo("graph -> output: %llu samples written, %llu dropped, %llu played as underrun after the first block (device: %.0f frames of underrun "
          "in all, including the start)",
          static_cast<unsigned long long>(output->written_samples()), static_cast<unsigned long long>(output->dropped_samples()),
          static_cast<unsigned long long>(output->underrun_samples()), underrun);
    QVERIFY(periods >= 300);
    QVERIFY(p50 >= 0.0 && p50 <= p99 && p99 <= p999);
    QVERIFY(output->written_samples() >= 2900);
    QCOMPARE(output->dropped_samples(), std::uint64_t{0});
}

//=============================================================================================================

void TestEngineSignalOutput::replacingTheNodeKeepsTheStream()
{
    // A recorded-back output, played by hand: one block of 50 samples per call
    StreamInfo info;
    info.name = "line";
    info.direction = StreamDirection::Output;
    info.format = SampleFormat::Float32;
    info.sfreq = 1000.0;
    info.channels.resize(1);
    info.channels[0].name = "AO 1";
    SampleStreamOptions options;
    options.capacitySamples = 1024;
    options.lockMemory = false;
    auto line = OutputCapture::create(info, options);
    QVERIFY(line);
    auto played = line->capture().reader(StreamReader::ReadMode::Lossless);
    QVERIFY(played);
    const auto graph_of = [](const std::shared_ptr<SignalOutput>& node, double level) {
        NodeGraph graph;
        graph.add("source", std::make_shared<RecordingSource>(MatrixXd::Constant(1, 500, level), nullptr, 1000.0)).add("out", node).connect("source", "out");
        return CompiledGraph::compile(graph, {.block_size = 50});
    };

    // The old graph plays two blocks; the new graph's node prepares while the old one still holds the writer
    auto oldNode = std::make_shared<SignalOutput>(line->output(), SignalOutput::Settings{});
    auto oldGraph = graph_of(oldNode, 0.25);
    QVERIFY(oldGraph);
    auto newNode = std::make_shared<SignalOutput>(line->output(), SignalOutput::Settings{});
    auto newGraph = graph_of(newNode, 0.5);
    QVERIFY(newGraph);
    for (int block = 0; block < 2; ++block) {
        QVERIFY((*oldGraph)->acquire(0ns) && (*oldGraph)->process());
        QVERIFY(line->play(50).ok());
    }
    // The swap: the old graph and its node go, the stream goes on with the new node
    oldGraph->reset();
    oldNode.reset();
    for (int block = 0; block < 2; ++block) {
        QVERIFY((*newGraph)->acquire(0ns) && (*newGraph)->process());
        QVERIFY(line->play(50).ok());
    }
    std::vector<float> emitted(200, -1.0F);
    std::size_t done = 0;
    while (done < emitted.size()) {
        auto view = played->acquire(1, 0ns, emitted.size() - done);
        QVERIFY(view);
        QVERIFY(decode(*view, StridedMatrixRef<float>::columnMajor(emitted.data() + done, 1, view->sampleCount())).ok());
        done += view->sampleCount();
        QVERIFY(played->release(*view).ok());
    }
    QCOMPARE(emitted[0], 0.25F);
    QCOMPARE(emitted[99], 0.25F);
    QCOMPARE(emitted[100], 0.5F);
    QCOMPARE(emitted[199], 0.5F);
    QCOMPARE(newNode->written_samples(), std::uint64_t{100});
    QCOMPARE(line->stats().fill, std::uint64_t{0});

    // With the last node the stream ends: its readers drain it and then see the end
    newGraph->reset();
    newNode.reset();
    QVERIFY(line->play(10).ok());
    auto rest = line->output().reader(StreamReader::ReadMode::Lossless);
    QVERIFY(!rest || !rest->acquire(1, 0ns));
}

//=============================================================================================================

void TestEngineSignalOutput::personOutputAndHoldFollowTheStream()
{
    // Sound reaches a person through the senses, a stimulator's current stimulates, an analog line reaches nobody
    auto device = AcquisitionDevice::open("simulated-audio://?channels=1&sfreq=1000");
    QVERIFY(device);
    SampleStream audio = device->findStream("audio");
    QCOMPARE(SignalOutput(audio, {}).spec().person_output, PersonOutput::Sensory);
    QCOMPARE(SignalOutput(audio, {.person_output = PersonOutput::Stimulation}).spec().person_output, PersonOutput::Stimulation);
    QCOMPARE(SignalOutput(audio, {}).spec().type, std::string("signal_output"));
    StreamInfo info;
    info.direction = StreamDirection::Output;
    info.channels.resize(2);
    QCOMPARE(person_output_of(info), PersonOutput::None);
    info.channels[1].kind = StreamChannelKind::Light;
    QCOMPARE(person_output_of(info), PersonOutput::Sensory);
    info.channels[0].kind = StreamChannelKind::MagneticStim;
    QCOMPARE(person_output_of(info), PersonOutput::Stimulation);

    // The declared hold of the node's safety settings goes into the stream's description
    QVERIFY(!audio.info()->holdLastDeclared);
    const std::array<SignalInfo, 1> in{{{1, 1000.0, nullptr}}};
    SignalOutput holding(audio, {.output = {.lead_samples = 0, .hold_on_underrun = true}});
    QVERIFY(holding.prepare(in, 10));
    QVERIFY(audio.info()->holdLastDeclared);
    QVERIFY(holding.output_settings().hold_on_underrun);
}

//=============================================================================================================

void TestEngineSignalOutput::registryCreatesOutputNodes()
{
    const NodeRegistry& registry = NodeRegistry::instance();
    QVERIFY(registry.has_node("signal_output") && registry.has_node("trigger_output"));
    auto audio = registry.create("signal_output", JSONObject{{"uri", "simulated-audio://?channels=2&sfreq=1000"}, {"channels", JSONArray{1, 0}}, {"gain", 0.5}, {"lead_samples", 20}, {"person_output", "stimulation"}});
    QVERIFY2(audio, audio ? "" : audio.error().message.c_str());
    const auto signal = std::dynamic_pointer_cast<SignalOutput>(*audio);
    QVERIFY(signal);
    QCOMPARE(signal->settings().channels, (std::vector<int>{1, 0}));
    QCOMPARE(signal->settings().gain, 0.5);
    QCOMPARE(signal->output_settings().lead_samples, Index{20});
    QCOMPARE(signal->spec().person_output, PersonOutput::Stimulation);

    // The node owns the device it opened and starts it in prepare()
    NodeGraph graph;
    graph.add("source", std::make_shared<RecordingSource>(MatrixXd::Constant(2, 300, 0.1), nullptr, 1000.0)).add("out", *audio).connect("source", "out");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 30});
    QVERIFY(compiled);
    QVERIFY(BlockExecutor(*compiled).run());
    QCOMPARE(signal->written_samples() + signal->dropped_samples(), std::uint64_t{300});

    auto trigger = registry.create("trigger_output", JSONObject{{"uri", "synthetic://?trigger_out=1&realtime=0"}, {"stream", "trigger_out"}, {"pulse_samples", 2}});
    QVERIFY2(trigger, trigger ? "" : trigger.error().message.c_str());
    QCOMPARE((*trigger)->spec().person_output, PersonOutput::None);
    QCOMPARE(std::dynamic_pointer_cast<TriggerOutput>(*trigger)->settings().pulse_samples, 2);

    const auto code = [&registry](const char* type, const JSONObject& attributes) {
        return registry.create(type, attributes).error().code;
    };
    QCOMPARE(code("signal_output", {}), EngineErrorCode::InvalidParameter);
    QCOMPARE(code("signal_output", JSONObject{{"uri", "simulated-audio://"}, {"person_output", "loud"}}), EngineErrorCode::InvalidParameter);
    QCOMPARE(code("signal_output", JSONObject{{"uri", "nosuch://"}}), EngineErrorCode::Source);
    QCOMPARE(code("trigger_output", JSONObject{{"uri", "simulated-audio://"}, {"stream", "trigger_out"}}), EngineErrorCode::Source);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestEngineSignalOutput)
#include "test_engine_signal_output.moc"
