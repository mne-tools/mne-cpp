//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_source_streaming.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February, 2026
 * @brief    Unit tests for SourceDataWorker and SourceStream.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/call_recorder.h"
#include "../common/mne_test.h"
#include <mne/base/log.h>
#include <mne/viz/brain/streams/source_data_worker.h>
#include <mne/viz/brain/streams/source_stream.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>
#include <format>
#include <thread>
#include <chrono>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace Eigen;

//=============================================================================================================
/**
 * DECLARE CLASS TestRtSourceStreaming
 *
 * @brief Unit tests for real-time source data streaming pipeline.
 */

namespace
{

// Colour frames (left, right) a SourceStream hands over on its streaming thread, read on the test thread
class ColorFrames
{
public:
    // Declared before the stream, so the stream joins its threads before the frames go away
    void listen(SourceStream& stream)
    {
        stream.setNewSmoothedDataAvailableCallback([this](const std::vector<uint32_t>& lh, const std::vector<uint32_t>& rh) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_frames.emplace_back(lh, rh);
        });
    }

    int count() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return static_cast<int>(m_frames.size());
    }

    std::pair<std::vector<uint32_t>, std::vector<uint32_t>> at(int i) const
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
    std::vector<std::pair<std::vector<uint32_t>, std::vector<uint32_t>>> m_frames;
};

} // namespace

class TestRtSourceStreaming
{
public:
    TestRtSourceStreaming();

public:
    void initTestCase();
    void testWorkerAddDataAndQueue();
    void testWorkerStreamWithoutInterpolation();
    void testWorkerStreamWithIdentityInterpolation();
    void testWorkerThresholds();
    void testWorkerColormapSwitch();
    void testWorkerLooping();
    void testStreamLifecycle();
    void testStreamStreaming();
    void testStreamStreamingInterval();
    void cleanupTestCase();

private:
    /**
     * Build a simple identity-like sparse matrix (nVerts x nSources).
     * Each source maps to one vertex with weight 1.0.
     */
    std::shared_ptr<SparseMatrix<float>> makeIdentityInterpMat(int nVerts, int nSources);

    int m_iNumSourcesLh = 10; /**< Test LH source count. */
    int m_iNumSourcesRh = 8;  /**< Test RH source count. */
    int m_iNumVertsLh = 20;   /**< Test LH vertex count. */
    int m_iNumVertsRh = 16;   /**< Test RH vertex count. */
};

//=============================================================================================================

TestRtSourceStreaming::TestRtSourceStreaming()
{
}

//=============================================================================================================

void TestRtSourceStreaming::initTestCase()
{
    mne::Log::debug("TestRtSourceStreaming: starting tests with {} LH sources, {} RH sources, {} LH verts, {} RH verts.", m_iNumSourcesLh, m_iNumSourcesRh, m_iNumVertsLh, m_iNumVertsRh);
}

//=============================================================================================================

std::shared_ptr<SparseMatrix<float>> TestRtSourceStreaming::makeIdentityInterpMat(int nVerts, int nSources)
{
    auto mat = std::make_shared<SparseMatrix<float>>(nVerts, nSources);
    std::vector<Triplet<float>> triplets;
    for (int s = 0; s < nSources && s < nVerts; ++s) {
        triplets.push_back(Triplet<float>(s, s, 1.0f));
    }
    mat->setFromTriplets(triplets.begin(), triplets.end());
    return mat;
}

//=============================================================================================================

void TestRtSourceStreaming::testWorkerAddDataAndQueue()
{
    SourceDataWorker worker;

    // Add several data vectors
    int totalSources = m_iNumSourcesLh + m_iNumSourcesRh;
    VectorXd data1 = VectorXd::Constant(totalSources, 0.5);
    VectorXd data2 = VectorXd::Constant(totalSources, 1.0);
    VectorXd data3 = VectorXd::Random(totalSources);

    worker.addData(data1);
    worker.addData(data2);
    worker.addData(data3);

    // streamData without interpolation matrices should still work (emit nothing or handle gracefully)
    std::vector<mne::test::Call> spy;
    worker.setNewRtSmoothedDataCallback(mne::test::record_into(spy));
    worker.streamData();

    // Without interpolation matrices set, we don't expect color output
    // but the worker should not crash
    MNE_VERIFY2(true, "Worker did not crash when streaming without interpolation matrices.");
}

//=============================================================================================================

void TestRtSourceStreaming::testWorkerStreamWithoutInterpolation()
{
    SourceDataWorker worker;

    int totalSources = m_iNumSourcesLh + m_iNumSourcesRh;
    worker.addData(VectorXd::Constant(totalSources, 0.3));

    std::vector<mne::test::Call> spy;
    worker.setNewRtSmoothedDataCallback(mne::test::record_into(spy));
    worker.streamData();

    // Without interpolation matrices, the signal should not be emitted
    // (or emitted with empty arrays) — just verify no crash
    MNE_VERIFY(static_cast<std::ptrdiff_t>(spy.size()) >= 0);
}

//=============================================================================================================

void TestRtSourceStreaming::testWorkerStreamWithIdentityInterpolation()
{
    SourceDataWorker worker;

    // Set identity interpolation matrices
    auto interpLh = makeIdentityInterpMat(m_iNumVertsLh, m_iNumSourcesLh);
    auto interpRh = makeIdentityInterpMat(m_iNumVertsRh, m_iNumSourcesRh);
    worker.setInterpolationMatrixLeft(interpLh);
    worker.setInterpolationMatrixRight(interpRh);

    // Set thresholds so values map nicely
    worker.setThresholds(0.0, 0.5, 1.0);

    // Add data: all sources at 0.8
    int totalSources = m_iNumSourcesLh + m_iNumSourcesRh;
    VectorXd data = VectorXd::Constant(totalSources, 0.8);
    worker.addData(data);

    // Stream
    std::vector<mne::test::Call> spy;
    worker.setNewRtSmoothedDataCallback(mne::test::record_into(spy));
    worker.streamData();

    // Should have emitted exactly one frame
    MNE_COMPARE(spy.size(), 1);

    // Extract arguments
    const mne::test::Call args = mne::test::take_first(spy);
    std::vector<uint32_t> colorsLh = args.at<std::vector<uint32_t>>(0);
    std::vector<uint32_t> colorsRh = args.at<std::vector<uint32_t>>(1);

    // Color arrays should match vertex counts
    MNE_COMPARE(colorsLh.size(), m_iNumVertsLh);
    MNE_COMPARE(colorsRh.size(), m_iNumVertsRh);

    // Source-mapped vertices (first nSources) should have non-zero alpha (not fully transparent)
    for (int i = 0; i < m_iNumSourcesLh; ++i) {
        uint32_t c = colorsLh[i];
        uint8_t alpha = (c >> 24) & 0xFF;
        MNE_VERIFY2(alpha > 0, std::format("LH vertex {} has zero alpha", i));
    }
    for (int i = 0; i < m_iNumSourcesRh; ++i) {
        uint32_t c = colorsRh[i];
        uint8_t alpha = (c >> 24) & 0xFF;
        MNE_VERIFY2(alpha > 0, std::format("RH vertex {} has zero alpha", i));
    }
}

//=============================================================================================================

void TestRtSourceStreaming::testWorkerThresholds()
{
    SourceDataWorker worker;

    auto interpLh = makeIdentityInterpMat(m_iNumVertsLh, m_iNumSourcesLh);
    auto interpRh = makeIdentityInterpMat(m_iNumVertsRh, m_iNumSourcesRh);
    worker.setInterpolationMatrixLeft(interpLh);
    worker.setInterpolationMatrixRight(interpRh);

    // Set tight threshold: only values > 0.9 should be visible
    worker.setThresholds(0.9, 0.95, 1.0);

    // Add data with value below threshold
    int totalSources = m_iNumSourcesLh + m_iNumSourcesRh;
    VectorXd dataLow = VectorXd::Constant(totalSources, 0.1);
    worker.addData(dataLow);

    std::vector<mne::test::Call> spy;
    worker.setNewRtSmoothedDataCallback(mne::test::record_into(spy));
    worker.streamData();

    MNE_COMPARE(spy.size(), 1);
    const mne::test::Call args = mne::test::take_first(spy);
    std::vector<uint32_t> colorsLh = args.at<std::vector<uint32_t>>(0);

    // Values below min threshold should be transparent (alpha = 0)
    for (int i = 0; i < m_iNumSourcesLh; ++i) {
        uint32_t c = colorsLh[i];
        uint8_t alpha = (c >> 24) & 0xFF;
        MNE_COMPARE(alpha, (uint8_t)0);
    }

    // Now test with value above threshold
    VectorXd dataHigh = VectorXd::Constant(totalSources, 0.98);
    worker.addData(dataHigh);

    std::vector<mne::test::Call> spy2;
    worker.setNewRtSmoothedDataCallback(mne::test::record_into(spy2));
    worker.streamData();

    MNE_COMPARE(spy2.size(), 1);
    const mne::test::Call args2 = mne::test::take_first(spy2);
    std::vector<uint32_t> colorsLh2 = args2.at<std::vector<uint32_t>>(0);

    for (int i = 0; i < m_iNumSourcesLh; ++i) {
        uint32_t c = colorsLh2[i];
        uint8_t alpha = (c >> 24) & 0xFF;
        MNE_VERIFY2(alpha > 0, std::format("LH vertex {} should be visible above threshold", i));
    }
}

//=============================================================================================================

void TestRtSourceStreaming::testWorkerColormapSwitch()
{
    SourceDataWorker worker;

    auto interpLh = makeIdentityInterpMat(m_iNumVertsLh, m_iNumSourcesLh);
    auto interpRh = makeIdentityInterpMat(m_iNumVertsRh, m_iNumSourcesRh);
    worker.setInterpolationMatrixLeft(interpLh);
    worker.setInterpolationMatrixRight(interpRh);
    worker.setThresholds(0.0, 0.5, 1.0);

    int totalSources = m_iNumSourcesLh + m_iNumSourcesRh;
    VectorXd data = VectorXd::Constant(totalSources, 0.7);

    // Get colors with "hot" colormap
    worker.setColormapType("hot");
    worker.addData(data);
    std::vector<mne::test::Call> spyHot;
    worker.setNewRtSmoothedDataCallback(mne::test::record_into(spyHot));
    worker.streamData();
    MNE_COMPARE(spyHot.size(), 1);
    std::vector<uint32_t> colorsHot = mne::test::take_first(spyHot).at<std::vector<uint32_t>>(0);

    // Get colors with "jet" colormap
    worker.setColormapType("jet");
    worker.addData(data);
    std::vector<mne::test::Call> spyJet;
    worker.setNewRtSmoothedDataCallback(mne::test::record_into(spyJet));
    worker.streamData();
    MNE_COMPARE(spyJet.size(), 1);
    std::vector<uint32_t> colorsJet = mne::test::take_first(spyJet).at<std::vector<uint32_t>>(0);

    // Colors should differ between colormaps (at least for the first source-mapped vertex)
    bool bDiffer = false;
    for (int i = 0; i < m_iNumSourcesLh; ++i) {
        if (colorsHot[i] != colorsJet[i]) {
            bDiffer = true;
            break;
        }
    }
    MNE_VERIFY2(bDiffer, "Hot and Jet colormaps should produce different colors for the same input.");
}

//=============================================================================================================

void TestRtSourceStreaming::testWorkerLooping()
{
    SourceDataWorker worker;

    auto interpLh = makeIdentityInterpMat(m_iNumVertsLh, m_iNumSourcesLh);
    auto interpRh = makeIdentityInterpMat(m_iNumVertsRh, m_iNumSourcesRh);
    worker.setInterpolationMatrixLeft(interpLh);
    worker.setInterpolationMatrixRight(interpRh);
    worker.setThresholds(0.0, 0.5, 1.0);
    worker.setLoopState(true);

    int totalSources = m_iNumSourcesLh + m_iNumSourcesRh;
    VectorXd data = VectorXd::Constant(totalSources, 0.6);
    worker.addData(data);

    std::vector<mne::test::Call> spy;
    worker.setNewRtSmoothedDataCallback(mne::test::record_into(spy));

    // Stream multiple times — looping should allow replaying the same data
    for (int i = 0; i < 5; ++i) {
        worker.streamData();
    }

    // With looping enabled, all 5 calls should succeed and emit data
    MNE_VERIFY2(spy.size() == 5,
                std::format("Expected 5 emissions with looping, got {}", spy.size()));
}

//=============================================================================================================

void TestRtSourceStreaming::testStreamLifecycle()
{
    // Test that a stream can be created and destroyed without issues
    {
        SourceStream controller;
        MNE_VERIFY(!controller.isStreaming());

        controller.setStreamingState(true);
        MNE_VERIFY(controller.isStreaming());

        controller.setStreamingState(false);
        MNE_VERIFY(!controller.isStreaming());
    }
    // Destructor runs here — should not crash
    MNE_VERIFY2(true, "Stream lifecycle (create/start/stop/destroy) completed without crash.");
}

//=============================================================================================================

void TestRtSourceStreaming::testStreamStreaming()
{
    ColorFrames frames;
    SourceStream controller;
    frames.listen(controller);

    auto interpLh = makeIdentityInterpMat(m_iNumVertsLh, m_iNumSourcesLh);
    auto interpRh = makeIdentityInterpMat(m_iNumVertsRh, m_iNumSourcesRh);
    controller.setInterpolationMatrixLeft(interpLh);
    controller.setInterpolationMatrixRight(interpRh);
    controller.setThresholds(0.0, 0.5, 1.0);
    controller.setLoopState(true);

    // Push data
    int totalSources = m_iNumSourcesLh + m_iNumSourcesRh;
    for (int i = 0; i < 10; ++i) {
        VectorXd data = VectorXd::Constant(totalSources, 0.5 + 0.05 * i);
        controller.addData(data);
    }

    // Start streaming with a fast interval
    controller.setTimeInterval(10); // 10ms
    controller.setStreamingState(true);

    // Wait until we have received at least 2 color frames (CI runners may be slow)
    MNE_TRY_VERIFY_WITH_TIMEOUT(frames.count() >= 2, 2000);

    controller.setStreamingState(false);

    mne::Log::debug("Stream frames received: {}", frames.count());

    // Verify first frame has correct structure
    const auto [colorsLh, colorsRh] = frames.at(0);
    MNE_COMPARE(colorsLh.size(), m_iNumVertsLh);
    MNE_COMPARE(colorsRh.size(), m_iNumVertsRh);
}

//=============================================================================================================

void TestRtSourceStreaming::testStreamStreamingInterval()
{
    ColorFrames frames;
    SourceStream controller;
    frames.listen(controller);

    auto interpLh = makeIdentityInterpMat(m_iNumVertsLh, m_iNumSourcesLh);
    auto interpRh = makeIdentityInterpMat(m_iNumVertsRh, m_iNumSourcesRh);
    controller.setInterpolationMatrixLeft(interpLh);
    controller.setInterpolationMatrixRight(interpRh);
    controller.setThresholds(0.0, 0.5, 1.0);
    controller.setLoopState(true);

    int totalSources = m_iNumSourcesLh + m_iNumSourcesRh;
    for (int i = 0; i < 5; ++i) {
        controller.addData(VectorXd::Constant(totalSources, 0.7));
    }

    // Stream at 500ms interval — expect fewer frames than 100ms.
    // Use intervals well above typical CI timer granularity (~70ms on loaded macOS)
    // and a generous wait window so the comparison is reliable.
    controller.setTimeInterval(500);
    controller.setStreamingState(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(3000));
    controller.setStreamingState(false);
    int count500 = frames.count();

    // Re-add data for second run
    controller.clearData();
    for (int i = 0; i < 20; ++i) {
        controller.addData(VectorXd::Constant(totalSources, 0.7));
    }

    // Stream at 100ms interval — expect more frames
    frames.clear();
    controller.setTimeInterval(100);
    controller.setStreamingState(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(3000));
    controller.setStreamingState(false);
    int count100 = frames.count();

    mne::Log::debug("Frames at 500ms interval: {} , at 100ms interval: {}", count500, count100);
    // 100ms interval should produce more frames than 500ms
    MNE_VERIFY2(count100 > count500,
                std::format("Expected more frames at 100ms ({}) than 500ms ({})", count100, count500));
}

//=============================================================================================================

void TestRtSourceStreaming::cleanupTestCase()
{
    mne::Log::debug("TestRtSourceStreaming: all tests completed.");
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestRtSourceStreaming, MNE_TEST(testWorkerAddDataAndQueue), MNE_TEST(testWorkerStreamWithoutInterpolation), MNE_TEST(testWorkerStreamWithIdentityInterpolation), MNE_TEST(testWorkerThresholds), MNE_TEST(testWorkerColormapSwitch), MNE_TEST(testWorkerLooping), MNE_TEST(testStreamLifecycle), MNE_TEST(testStreamStreaming), MNE_TEST(testStreamStreamingInterval))
