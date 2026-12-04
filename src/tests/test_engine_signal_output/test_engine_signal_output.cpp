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
    auto output = std::make_shared<SignalOutput>(audio, SignalOutput::Settings{.channels = {0, 1}, .gain = 2.0, .lead_samples = 40});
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

    // One writer per stream: a second node cannot take it while the first holds it
    auto fresh = AcquisitionDevice::open("simulated-audio://?channels=2&sfreq=1000");
    QVERIFY(fresh);
    audio = fresh->findStream("audio");
    SignalOutput holder(audio, {});
    QVERIFY(holder.prepare(in, 10));
    QCOMPARE(SignalOutput(audio, {}).prepare(in, 10).error().code, EngineErrorCode::Source);
    SignalOutput unprepared(audio, {});
    QCOMPARE(unprepared.process({}, {}).error(), EngineErrorCode::NotPrepared);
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
    auto output = std::make_shared<SignalOutput>(device->findStream("audio"), SignalOutput::Settings{.gain = 1e4, .lead_samples = 30});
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
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestEngineSignalOutput)
#include "test_engine_signal_output.moc"
