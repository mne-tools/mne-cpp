//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_sensor_streaming.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February, 2026
 * @brief    Tests for SensorDataWorker and SensorStream.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/brain/streams/sensor_data_worker.h>
#include <mne/viz/brain/streams/periodictask.h>
#include <mne/viz/brain/streams/sensor_stream.h>
#include <mne/viz/brain/rendertypes.h>
#include <mne/viz/brain/viewstate.h>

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

#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace mne::viz;

//=============================================================================================================
/**
 * @brief Test class for real-time sensor data streaming.
 */

namespace
{

// Records each callback invocation as a row of QVariants, as QSignalSpy does for signals
template<typename Calls>
auto recordInto(Calls& calls)
{
    return [&calls](const auto&... args) {
        calls.append(QList<QVariant>{QVariant::fromValue(args)...});
    };
}

// Colour frames a SensorStream hands over on its streaming thread, read on the test thread
class ColorFrames
{
public:
    // Declared before the stream, so the stream joins its threads before the frames go away
    void listen(SensorStream& stream)
    {
        stream.setNewSensorColorsAvailableCallback([this](const std::string&, const std::vector<uint32_t>& colors) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_frames.push_back(colors);
        });
    }

    int count() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return static_cast<int>(m_frames.size());
    }

    std::vector<uint32_t> at(int i) const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_frames.at(static_cast<std::size_t>(i));
    }

    void clear()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_frames.clear();
    }

private:
    mutable std::mutex m_mutex;
    std::vector<std::vector<uint32_t>> m_frames;
};

} // namespace

class TestSensorStreaming : public QObject
{
    Q_OBJECT

private slots:
    // ── Worker tests ───────────────────────────────────────────────────

    void testWorkerAddData();
    void testWorkerClear();
    void testWorkerStreamDataNoMapping();
    void testWorkerStreamDataWithMapping();
    void testWorkerAveraging();
    void testWorkerLooping();
    void testWorkerQueueCap();
    void testWorkerMappingMatrixDimensionMismatch();
    void testWorkerColorOutput();
    void testWorkerSymmetricNormalization();
    void testWorkerColormapChange();
    void testWorkerMneColormapIsDiverging();
    void testWorkerSFreq();

    // ── Stream tests ───────────────────────────────────────────────────

    void testStreamConstruction();
    void testStreamStreamingState();
    void testStreamDeliversColors();
    void testStreamClearData();

    // ── Integration tests ──────────────────────────────────────────────

    void testEndToEndStreaming();
    void testMultipleStreamCycles();
    void testEmptyQueueBehavior();

    // ── PeriodicTask (streaming thread) ────────────────────────────────

    void testPeriodicTaskTicksOnlyWhileRunning();
    void testPeriodicTaskDestroyDuringTick();
    void testStreamCallbacksWithoutEventLoop();
};

//=============================================================================================================
// HELPER FUNCTIONS
//=============================================================================================================

/**
 * Create a simple identity-like dense mapping matrix.
 * Returns an (nVertices x nSensors) matrix where each vertex is mapped
 * to the nearest sensor with weight 1.0.
 */
static std::shared_ptr<Eigen::MatrixXf> createTestMapping(int nVertices, int nSensors)
{
    auto mat = std::make_shared<Eigen::MatrixXf>(nVertices, nSensors);
    mat->setZero();

    // Simple round-robin allocation: vertex i maps to sensor i % nSensors
    for (int i = 0; i < nVertices; ++i) {
        (*mat)(i, i % nSensors) = 1.0f;
    }
    return mat;
}

/**
 * Create a uniform mapping matrix where every vertex gets the average of all sensors.
 */
static std::shared_ptr<Eigen::MatrixXf> createUniformMapping(int nVertices, int nSensors)
{
    auto mat = std::make_shared<Eigen::MatrixXf>(nVertices, nSensors);
    mat->setConstant(1.0f / nSensors);
    return mat;
}

//=============================================================================================================
// WORKER TESTS
//=============================================================================================================

void TestSensorStreaming::testWorkerAddData()
{
    // Unsmoothed streaming hands out the queued measurements in arrival order
    SensorDataWorker worker;
    worker.setStreamSmoothedData(false);
    worker.setLoopState(false);
    QList<QList<QVariant>> spy;
    worker.setNewRtRawSensorDataCallback(recordInto(spy));
    for (float v : {1.0f, 2.0f, 3.0f})
        worker.addData(Eigen::VectorXf::Constant(4, v));
    for (int i = 0; i < 4; ++i)
        worker.streamData();
    QCOMPARE(spy.count(), 3);
    for (int i = 0; i < 3; ++i)
        QCOMPARE(spy.at(i).at(0).value<Eigen::VectorXf>(), Eigen::VectorXf::Constant(4, i + 1.0f).eval());
}

//=============================================================================================================

void TestSensorStreaming::testWorkerClear()
{
    SensorDataWorker worker;
    Eigen::VectorXf data(10);
    data.setRandom();

    worker.addData(data);
    worker.addData(data);
    worker.clear();

    // After clear, streaming should produce no output (no data in queue)
    QList<QList<QVariant>> spy;
    worker.setNewRtSensorColorsCallback(recordInto(spy));
    worker.streamData();
    QCOMPARE(spy.count(), 0);
}

//=============================================================================================================

void TestSensorStreaming::testWorkerStreamDataNoMapping()
{
    SensorDataWorker worker;
    Eigen::VectorXf data(10);
    data.setRandom();

    worker.addData(data);

    // Without mapping matrix, streamData should not emit
    QList<QList<QVariant>> spy;
    worker.setNewRtSensorColorsCallback(recordInto(spy));
    worker.streamData();
    QCOMPARE(spy.count(), 0);
}

//=============================================================================================================

void TestSensorStreaming::testWorkerStreamDataWithMapping()
{
    SensorDataWorker worker;
    const int nSensors = 5;
    const int nVertices = 20;

    auto mapping = createTestMapping(nVertices, nSensors);
    worker.setMappingMatrix("head", mapping);

    Eigen::VectorXf data(nSensors);
    data << 1.0f, 0.5f, -0.5f, -1.0f, 0.0f;
    worker.addData(data);

    QList<QList<QVariant>> spy;
    worker.setNewRtSensorColorsCallback(recordInto(spy));
    worker.streamData();

    QCOMPARE(spy.count(), 1);

    QList<QVariant> args = spy.takeFirst();
    QCOMPARE(args.at(0).value<std::string>(), std::string("head"));
    std::vector<uint32_t> colors = args.at(1).value<std::vector<uint32_t>>();
    QCOMPARE(colors.size(), nVertices);

    // All vertices should have full alpha (0xFF in high byte)
    for (int i = 0; i < std::ssize(colors); ++i) {
        uint32_t alpha = (colors[i] >> 24) & 0xFF;
        QCOMPARE(alpha, 0xFFu);
    }
}

//=============================================================================================================

void TestSensorStreaming::testWorkerAveraging()
{
    SensorDataWorker worker;
    const int nSensors = 3;
    const int nVertices = 6;

    auto mapping = createUniformMapping(nVertices, nSensors);
    worker.setMappingMatrix("head", mapping);
    worker.setNumberAverages(3);

    // Add 3 samples
    Eigen::VectorXf d1(nSensors);
    d1 << 1.0f, 2.0f, 3.0f;
    Eigen::VectorXf d2(nSensors);
    d2 << 4.0f, 5.0f, 6.0f;
    Eigen::VectorXf d3(nSensors);
    d3 << 7.0f, 8.0f, 9.0f;

    worker.addData(d1);
    worker.addData(d2);
    worker.addData(d3);

    QList<QList<QVariant>> spy;
    worker.setNewRtSensorColorsCallback(recordInto(spy));

    // First call: pops d1, starts accumulating (1/3) — no emission
    worker.streamData();
    QCOMPARE(spy.count(), 0);

    // Second call: pops d2, accumulates (2/3) — no emission
    worker.streamData();
    QCOMPARE(spy.count(), 0);

    // Third call: pops d3, accumulates (3/3) — should emit averaged result
    worker.streamData();
    QCOMPARE(spy.count(), 1);

    std::vector<uint32_t> colors = spy.takeFirst().at(1).value<std::vector<uint32_t>>();
    QCOMPARE(colors.size(), nVertices);
}

//=============================================================================================================

void TestSensorStreaming::testWorkerLooping()
{
    SensorDataWorker worker;
    const int nSensors = 3;
    const int nVertices = 6;

    auto mapping = createUniformMapping(nVertices, nSensors);
    worker.setMappingMatrix("head", mapping);
    worker.setLoopState(true);

    Eigen::VectorXf data(nSensors);
    data << 1.0f, 2.0f, 3.0f;
    worker.addData(data);

    QList<QList<QVariant>> spy;
    worker.setNewRtSensorColorsCallback(recordInto(spy));

    // First call: takes from queue
    worker.streamData();
    QCOMPARE(spy.count(), 1);

    // Queue is empty now, but loop queue should replay
    worker.streamData();
    QCOMPARE(spy.count(), 2);

    worker.streamData();
    QCOMPARE(spy.count(), 3);
}

//=============================================================================================================

void TestSensorStreaming::testWorkerQueueCap()
{
    // The queue holds at most one second of data
    SensorDataWorker worker;
    worker.setStreamSmoothedData(false);
    worker.setLoopState(false);
    worker.setSFreq(10.0);
    QList<QList<QVariant>> spy;
    worker.setNewRtRawSensorDataCallback(recordInto(spy));
    for (int i = 0; i < 20; ++i)
        worker.addData(Eigen::VectorXf::Constant(3, i));
    for (int i = 0; i < 20; ++i)
        worker.streamData();
    QCOMPARE(spy.count(), 10);
    QCOMPARE(spy.first().at(0).value<Eigen::VectorXf>()(0), 0.0f);
}

//=============================================================================================================

void TestSensorStreaming::testWorkerMappingMatrixDimensionMismatch()
{
    SensorDataWorker worker;
    const int nSensors = 5;
    const int nVertices = 10;

    auto mapping = createTestMapping(nVertices, nSensors);
    worker.setMappingMatrix("head", mapping);

    // Feed data with wrong number of sensors
    Eigen::VectorXf wrongData(nSensors + 3);
    wrongData.setRandom();
    worker.addData(wrongData);

    QList<QList<QVariant>> spy;
    worker.setNewRtSensorColorsCallback(recordInto(spy));
    worker.streamData();

    // Should not emit due to dimension mismatch
    QCOMPARE(spy.count(), 0);
}

//=============================================================================================================

void TestSensorStreaming::testWorkerColorOutput()
{
    SensorDataWorker worker;
    const int nSensors = 2;
    const int nVertices = 4;

    // Create mapping where vertex 0,1 map to sensor 0, vertex 2,3 map to sensor 1
    auto mapping = std::make_shared<Eigen::MatrixXf>(nVertices, nSensors);
    mapping->setZero();
    (*mapping)(0, 0) = 1.0f;
    (*mapping)(1, 0) = 1.0f;
    (*mapping)(2, 1) = 1.0f;
    (*mapping)(3, 1) = 1.0f;

    worker.setMappingMatrix("head", mapping);

    // Feed equal and opposite sensor values
    Eigen::VectorXf data(nSensors);
    data << 1.0f, -1.0f;
    worker.addData(data);

    QList<QList<QVariant>> spy;
    worker.setNewRtSensorColorsCallback(recordInto(spy));
    worker.streamData();

    QCOMPARE(spy.count(), 1);
    std::vector<uint32_t> colors = spy.takeFirst().at(1).value<std::vector<uint32_t>>();
    QCOMPARE(colors.size(), nVertices);

    // Vertices 0,1 (sensor 0 = +1.0) should have opposite color to vertices 2,3 (sensor 1 = -1.0)
    // With symmetric normalization: +1.0/1.0 * 0.5 + 0.5 = 1.0, -1.0/1.0 * 0.5 + 0.5 = 0.0
    // So vertices 0,1 should be different from vertices 2,3
    QVERIFY(colors[0] == colors[1]); // Same sensor
    QVERIFY(colors[2] == colors[3]); // Same sensor
    QVERIFY(colors[0] != colors[2]); // Different sensors, opposite values
}

//=============================================================================================================

void TestSensorStreaming::testWorkerSymmetricNormalization()
{
    SensorDataWorker worker;
    const int nSensors = 1;
    const int nVertices = 3;

    // 1:1 mapping with different weights
    auto mapping = std::make_shared<Eigen::MatrixXf>(nVertices, nSensors);
    (*mapping)(0, 0) = 1.0f;  // Will get +1.0 * data
    (*mapping)(1, 0) = 0.0f;  // Will get 0.0
    (*mapping)(2, 0) = -1.0f; // Will get -1.0 * data

    worker.setMappingMatrix("head", mapping);

    Eigen::VectorXf data(nSensors);
    data << 2.0f;
    worker.addData(data);

    QList<QList<QVariant>> spy;
    worker.setNewRtSensorColorsCallback(recordInto(spy));
    worker.streamData();

    QCOMPARE(spy.count(), 1);
    std::vector<uint32_t> colors = spy.takeFirst().at(1).value<std::vector<uint32_t>>();
    QCOMPARE(colors.size(), nVertices);

    // Mapped values: +2.0, 0.0, -2.0. maxAbs = 2.0
    // Normalized: (2.0/2.0)*0.5+0.5=1.0, (0/2.0)*0.5+0.5=0.5, (-2.0/2.0)*0.5+0.5=0.0
    // Vertex 1 (normalized=0.5) should be the mid-color
    // Vertex 0 (normalized=1.0) and vertex 2 (normalized=0.0) should be at the extremes
    QVERIFY(colors[0] != colors[1]); // Extreme vs mid
    QVERIFY(colors[1] != colors[2]); // Mid vs opposite extreme
    QVERIFY(colors[0] != colors[2]); // Opposite extremes
}

//=============================================================================================================

void TestSensorStreaming::testWorkerColormapChange()
{
    SensorDataWorker worker;
    const int nSensors = 1;
    const int nVertices = 3;

    auto mapping = std::make_shared<Eigen::MatrixXf>(nVertices, nSensors);
    (*mapping)(0, 0) = 1.0f;
    (*mapping)(1, 0) = 0.0f;
    (*mapping)(2, 0) = -1.0f;

    worker.setMappingMatrix("head", mapping);

    Eigen::VectorXf data(nSensors);
    data << 1.0f;

    // Get colors with default colormap (MNE)
    worker.addData(data);
    QList<QList<QVariant>> spy1;
    worker.setNewRtSensorColorsCallback(recordInto(spy1));
    worker.streamData();
    QCOMPARE(spy1.count(), 1);
    std::vector<uint32_t> colorsDefault = spy1.takeFirst().at(1).value<std::vector<uint32_t>>();

    // Change colormap and get new colors
    worker.setColormapType("Hot");
    worker.addData(data);
    QList<QList<QVariant>> spy2;
    worker.setNewRtSensorColorsCallback(recordInto(spy2));
    worker.streamData();
    QCOMPARE(spy2.count(), 1);
    std::vector<uint32_t> colorsHot = spy2.takeFirst().at(1).value<std::vector<uint32_t>>();

    // Colors should differ between colormaps for at least some vertices
    bool anyDifferent = false;
    for (int i = 0; i < nVertices; ++i) {
        if (colorsDefault[i] != colorsHot[i]) {
            anyDifferent = true;
            break;
        }
    }
    QVERIFY(anyDifferent);
}

//=============================================================================================================

void TestSensorStreaming::testWorkerSFreq()
{
    // Sampling frequencies below 1 Hz still keep one sample
    SensorDataWorker worker;
    worker.setStreamSmoothedData(false);
    worker.setLoopState(false);
    worker.setSFreq(0.5);
    QList<QList<QVariant>> spy;
    worker.setNewRtRawSensorDataCallback(recordInto(spy));
    worker.addData(Eigen::VectorXf::Constant(3, 1.0f));
    worker.addData(Eigen::VectorXf::Constant(3, 2.0f));
    worker.streamData();
    worker.streamData();
    QCOMPARE(spy.count(), 1);
}

//=============================================================================================================
// STREAM TESTS
//=============================================================================================================

void TestSensorStreaming::testStreamConstruction()
{
    SensorStream controller;
    QVERIFY(!controller.isStreaming());
}

//=============================================================================================================

void TestSensorStreaming::testStreamStreamingState()
{
    SensorStream controller;

    QVERIFY(!controller.isStreaming());

    controller.setStreamingState(true);
    QVERIFY(controller.isStreaming());

    controller.setStreamingState(false);
    QVERIFY(!controller.isStreaming());
}

//=============================================================================================================

void TestSensorStreaming::testStreamDeliversColors()
{
    ColorFrames frames;
    SensorStream controller;
    frames.listen(controller);

    const int nSensors = 3;
    const int nVertices = 6;

    auto mapping = createUniformMapping(nVertices, nSensors);
    controller.setMappingMatrix("head", mapping);
    controller.setColormapType("Hot");
    controller.setLoopState(true);

    Eigen::VectorXf data(nSensors);
    data << 1.0f, 0.5f, -0.5f;
    controller.addData(data);

    // Start streaming and wait for at least one frame
    controller.setStreamingState(true);
    QTRY_VERIFY_WITH_TIMEOUT(frames.count() >= 1, 2000);

    controller.setStreamingState(false);

    // Verify the delivered data structure
    QCOMPARE(frames.at(0).size(), nVertices);
}

//=============================================================================================================

void TestSensorStreaming::testStreamClearData()
{
    ColorFrames frames;
    SensorStream controller;
    frames.listen(controller);
    controller.setMappingMatrix("head", createUniformMapping(6, 5));
    controller.addData(Eigen::VectorXf::Constant(5, 1.0f));
    controller.addData(Eigen::VectorXf::Constant(5, 2.0f));

    // Cleared data is never streamed
    controller.clearData();
    controller.setStreamingState(true);
    QTest::qWait(300);
    controller.setStreamingState(false);
    QCOMPARE(frames.count(), 0);
}

//=============================================================================================================
// INTEGRATION TESTS
//=============================================================================================================

void TestSensorStreaming::testEndToEndStreaming()
{
    ColorFrames frames;
    SensorStream controller;
    frames.listen(controller);

    const int nSensors = 4;
    const int nVertices = 12;

    auto mapping = createTestMapping(nVertices, nSensors);
    controller.setMappingMatrix("head", mapping);
    controller.setColormapType("MNE");
    controller.setLoopState(false);
    controller.setNumberAverages(1);
    controller.setTimeInterval(10); // 100 fps for faster test

    // Feed multiple time points
    for (int t = 0; t < 10; ++t) {
        Eigen::VectorXf data(nSensors);
        data.setRandom();
        controller.addData(data);
    }

    controller.setStreamingState(true);

    // Wait for several frames
    QTRY_VERIFY_WITH_TIMEOUT(frames.count() >= 3, 2000);

    controller.setStreamingState(false);

    // Each frame should have the right number of vertices
    for (int i = 0; i < frames.count(); ++i) {
        QCOMPARE(frames.at(i).size(), nVertices);
    }
}

//=============================================================================================================

void TestSensorStreaming::testMultipleStreamCycles()
{
    ColorFrames frames;
    SensorStream controller;
    frames.listen(controller);

    const int nSensors = 3;
    const int nVertices = 6;

    auto mapping = createUniformMapping(nVertices, nSensors);
    controller.setMappingMatrix("head", mapping);
    controller.setLoopState(true);
    controller.setTimeInterval(10);

    Eigen::VectorXf data(nSensors);
    data << 1.0f, 0.0f, -1.0f;
    controller.addData(data);

    // First streaming cycle
    controller.setStreamingState(true);
    QTRY_VERIFY_WITH_TIMEOUT(frames.count() >= 1, 2000);
    controller.setStreamingState(false);

    // Second streaming cycle
    frames.clear();
    controller.setStreamingState(true);
    QTRY_VERIFY_WITH_TIMEOUT(frames.count() >= 1, 2000);
    controller.setStreamingState(false);
}

//=============================================================================================================

void TestSensorStreaming::testEmptyQueueBehavior()
{
    ColorFrames frames;
    SensorStream controller;
    frames.listen(controller);

    const int nSensors = 3;
    const int nVertices = 6;

    auto mapping = createUniformMapping(nVertices, nSensors);
    controller.setMappingMatrix("head", mapping);
    controller.setLoopState(false); // No looping

    // Don't add any data

    controller.setStreamingState(true);
    QTest::qWait(100); // Wait 100ms
    controller.setStreamingState(false);

    // Should not have delivered anything (empty queue, no looping)
    QCOMPARE(frames.count(), 0);
}

//=============================================================================================================

void TestSensorStreaming::testPeriodicTaskTicksOnlyWhileRunning()
{
    std::atomic<int> ticks{0};
    PeriodicTask task([&ticks] { ++ticks; });

    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    QCOMPARE(ticks.load(), 0);
    QVERIFY(!task.isRunning());

    task.start(std::chrono::milliseconds(5));
    QVERIFY(task.isRunning());
    QTRY_VERIFY_WITH_TIMEOUT(ticks.load() >= 3, 2000);

    task.stop();
    QVERIFY(!task.isRunning());
    // A tick already in flight may still finish; afterwards the count must stay put.
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const int stopped = ticks.load();
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    QCOMPARE(ticks.load(), stopped);

    task.start(std::chrono::milliseconds(5));
    QTRY_VERIFY_WITH_TIMEOUT(ticks.load() > stopped, 2000);
}

//=============================================================================================================

void TestSensorStreaming::testPeriodicTaskDestroyDuringTick()
{
    std::atomic<bool> inTick{false};
    std::atomic<bool> tickFinished{false};
    {
        PeriodicTask task([&] {
            inTick = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            tickFinished = true;
        });
        task.start(std::chrono::milliseconds(1));
        QTRY_VERIFY_WITH_TIMEOUT(inTick.load(), 2000);
    }
    // The destructor joins: the running tick completed before it returned.
    QVERIFY(tickFinished.load());
}

//=============================================================================================================

void TestSensorStreaming::testStreamCallbacksWithoutEventLoop()
{
    // The Qt-free stream delivers colours on its streaming thread; no event loop is involved
    SensorStream stream;
    std::atomic<int> delivered{0};
    std::atomic<std::size_t> vertexCount{0};
    stream.setNewSensorColorsAvailableCallback([&](const std::string& key, const std::vector<uint32_t>& colors) {
        if (key == "head") {
            vertexCount = colors.size();
            ++delivered;
        }
    });
    stream.setMappingMatrix("head", createTestMapping(20, 5));
    stream.addData(Eigen::VectorXf::Constant(5, 1.0f));
    stream.setTimeInterval(5);
    stream.setStreamingState(true);
    for (int i = 0; i < 400 && delivered.load() == 0; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    stream.setStreamingState(false);
    QVERIFY(delivered.load() > 0);
    QCOMPARE(vertexCount.load(), std::size_t(20));
}

//=============================================================================================================

void TestSensorStreaming::testWorkerMneColormapIsDiverging()
{
    // The default "MNE" map is the diverging map of the static field map: zero field is grey, not Jet's green
    SensorDataWorker worker;
    auto mapping = std::make_shared<Eigen::MatrixXf>(3, 1);
    *mapping << 1.0f, 0.0f, -1.0f;
    worker.setMappingMatrix("head", mapping);
    worker.addData(Eigen::VectorXf::Constant(1, 1.0f));
    QList<QList<QVariant>> spy;
    worker.setNewRtSensorColorsCallback(recordInto(spy));
    worker.streamData();
    QCOMPARE(spy.count(), 1);
    const std::vector<uint32_t> colors = spy.takeFirst().at(1).value<std::vector<uint32_t>>();
    const Color zero = mne_analyze_color(0.5);
    QCOMPARE(colors.at(1), pack_abgr(zero.r, zero.g, zero.b));
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestSensorStreaming)

#include "test_sensor_streaming.moc"
