//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     source_stream.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Thread / timer plumbing tying the source data worker and per-hemisphere interpolation workers together.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "source_stream.h"

#include "source_data_worker.h"
#include "source_interpolation_matrix_worker.h"
#include "periodictask.h"
#include <mne/fs/label.h>
#include <mne/base/log.h>
#include <mne/base/thread_pool.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>
#include <utility>

namespace mne::viz
{

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

SourceStream::SourceStream()
{
    // Create data worker
    // streamData() runs on the streaming thread, which also calls the result callbacks.
    m_pWorker = std::make_unique<SourceDataWorker>();

    // Forward worker results to the callbacks of this stream
    m_pWorker->setNewRtSmoothedDataCallback([this](const std::vector<uint32_t>& colorsLh, const std::vector<uint32_t>& colorsRh) {
        if (m_newSmoothedDataAvailableCallback) {
            m_newSmoothedDataAvailableCallback(colorsLh, colorsRh);
        }
    });
    m_pWorker->setNewRtRawDataCallback([this](const Eigen::VectorXd& dataLh, const Eigen::VectorXd& dataRh) {
        if (m_newRawDataAvailableCallback) {
            m_newRawDataAvailableCallback(dataLh, dataRh);
        }
    });

    // Streaming thread driving the cadence
    m_pStreamTask = std::make_unique<PeriodicTask>([worker = m_pWorker.get()] { worker->streamData(); });

    // Create interpolation matrix worker
    // One pool thread runs the recomputations in request order.
    m_pInterpWorker = std::make_unique<SourceInterpolationMatrixWorker>();
    m_pInterpPool = std::make_unique<mne::ThreadPool>(1);

    // Forward interpolation results: auto-apply to data worker + re-emit
    m_pInterpWorker->setNewInterpolationMatrixLeftAvailableCallback([this](const std::shared_ptr<Eigen::SparseMatrix<float>>& interpMat) {
        onNewInterpolationMatrixLeft(interpMat);
    });
    m_pInterpWorker->setNewInterpolationMatrixRightAvailableCallback([this](const std::shared_ptr<Eigen::SparseMatrix<float>>& interpMat) {
        onNewInterpolationMatrixRight(interpMat);
    });

    mne::Log::debug("SourceStream: Initialized with {} ms interval", m_iTimeInterval);
}

//=============================================================================================================

SourceStream::~SourceStream()
{
    // Join the threads while the workers are still alive. Pending
    // recomputations are skipped.
    m_bShuttingDown.store(true, std::memory_order_release);
    m_pStreamTask.reset();
    m_pInterpPool.reset();
}

//=============================================================================================================

void SourceStream::addData(const Eigen::VectorXd& data)
{
    if (m_pWorker) {
        // Direct call is thread-safe because SourceDataWorker uses a mutex
        m_pWorker->addData(data);
    }
}

//=============================================================================================================

void SourceStream::setInterpolationMatrixLeft(std::shared_ptr<Eigen::SparseMatrix<float>> mat)
{
    if (m_pWorker) {
        m_pWorker->setInterpolationMatrixLeft(std::move(mat));
    }
}

//=============================================================================================================

void SourceStream::setInterpolationMatrixRight(std::shared_ptr<Eigen::SparseMatrix<float>> mat)
{
    if (m_pWorker) {
        m_pWorker->setInterpolationMatrixRight(std::move(mat));
    }
}

//=============================================================================================================

void SourceStream::setStreamingState(bool state)
{
    m_bIsStreaming = state;

    if (state) {
        m_pStreamTask->start(std::chrono::milliseconds(m_iTimeInterval));
        mne::Log::debug("SourceStream: Streaming started at {} ms interval", m_iTimeInterval);
    } else {
        m_pStreamTask->stop();
        mne::Log::debug("SourceStream: Streaming stopped");
    }
}

//=============================================================================================================

bool SourceStream::isStreaming() const
{
    return m_bIsStreaming;
}

//=============================================================================================================

void SourceStream::setTimeInterval(int msec)
{
    m_iTimeInterval = std::max(1, msec);

    if (m_bIsStreaming) {
        m_pStreamTask->setInterval(std::chrono::milliseconds(m_iTimeInterval));
    }

    mne::Log::debug("SourceStream: Time interval set to {} ms", m_iTimeInterval);
}

//=============================================================================================================

void SourceStream::setNumberAverages(int numAvr)
{
    if (m_pWorker) {
        m_pWorker->setNumberAverages(numAvr);
    }
}

//=============================================================================================================

void SourceStream::setColormapType(const std::string& name)
{
    if (m_pWorker) {
        m_pWorker->setColormapType(name);
    }
}

//=============================================================================================================

void SourceStream::setThresholds(double min, double mid, double max)
{
    if (m_pWorker) {
        m_pWorker->setThresholds(min, mid, max);
    }
}

//=============================================================================================================

void SourceStream::setLoopState(bool enabled)
{
    if (m_pWorker) {
        m_pWorker->setLoopState(enabled);
    }
}

//=============================================================================================================

void SourceStream::setSFreq(double sFreq)
{
    if (m_pWorker) {
        m_pWorker->setSFreq(sFreq);
    }
}

//=============================================================================================================

void SourceStream::clearData()
{
    if (m_pWorker) {
        m_pWorker->clear();
    }
}

//=============================================================================================================

void SourceStream::setSurfaceColor(const std::vector<uint32_t>& baseColorsLh,
                                   const std::vector<uint32_t>& baseColorsRh)
{
    if (m_pWorker) {
        m_pWorker->setSurfaceColor(baseColorsLh, baseColorsRh);
    }
}

//=============================================================================================================

void SourceStream::setStreamSmoothedData(bool bStreamSmoothedData)
{
    if (m_pWorker) {
        m_pWorker->setStreamSmoothedData(bStreamSmoothedData);
    }
}

//=============================================================================================================

void SourceStream::setInterpolationFunction(const std::string& sInterpolationFunction)
{
    if (m_pInterpWorker) {
        m_pInterpWorker->setInterpolationFunction(sInterpolationFunction);
    }
}

//=============================================================================================================

void SourceStream::setCancelDistance(double dCancelDist)
{
    if (m_pInterpWorker) {
        m_pInterpWorker->setCancelDistance(dCancelDist);
    }
}

//=============================================================================================================

void SourceStream::setInterpolationInfoLeft(const Eigen::MatrixX3f& matVertices,
                                            const std::vector<Eigen::VectorXi>& vecNeighborVertices,
                                            const Eigen::VectorXi& vecSourceVertices)
{
    if (m_pInterpWorker) {
        m_pInterpWorker->setInterpolationInfoLeft(matVertices, vecNeighborVertices, vecSourceVertices);
    }
}

//=============================================================================================================

void SourceStream::setInterpolationInfoRight(const Eigen::MatrixX3f& matVertices,
                                             const std::vector<Eigen::VectorXi>& vecNeighborVertices,
                                             const Eigen::VectorXi& vecSourceVertices)
{
    if (m_pInterpWorker) {
        m_pInterpWorker->setInterpolationInfoRight(matVertices, vecNeighborVertices, vecSourceVertices);
    }
}

//=============================================================================================================

void SourceStream::recomputeInterpolation()
{
    if (m_pInterpWorker) {
        m_pInterpPool->submit([this] {
            if (!m_bShuttingDown.load(std::memory_order_acquire)) {
                m_pInterpWorker->computeInterpolationMatrix();
            }
        });
    }
}

//=============================================================================================================

void SourceStream::onNewInterpolationMatrixLeft(const std::shared_ptr<Eigen::SparseMatrix<float>>& interpMat)
{
    // Auto-forward to data worker so it immediately uses the new matrix
    if (m_pWorker) {
        m_pWorker->setInterpolationMatrixLeft(interpMat);
    }
    // Re-emit so external listeners can react
    if (m_newInterpolationMatrixLeftAvailableCallback) {
        m_newInterpolationMatrixLeftAvailableCallback(interpMat);
    }
}

//=============================================================================================================

void SourceStream::onNewInterpolationMatrixRight(const std::shared_ptr<Eigen::SparseMatrix<float>>& interpMat)
{
    // Auto-forward to data worker so it immediately uses the new matrix
    if (m_pWorker) {
        m_pWorker->setInterpolationMatrixRight(interpMat);
    }
    // Re-emit so external listeners can react
    if (m_newInterpolationMatrixRightAvailableCallback) {
        m_newInterpolationMatrixRightAvailableCallback(interpMat);
    }
}

//=============================================================================================================

void SourceStream::setVisualizationType(int iVisType)
{
    if (m_pInterpWorker) {
        m_pInterpWorker->setVisualizationType(iVisType);
    }
}

//=============================================================================================================

void SourceStream::setAnnotationInfoLeft(const Eigen::VectorXi& vecLabelIds,
                                         const std::vector<mne::Label>& lLabels,
                                         const Eigen::VectorXi& vecVertNo)
{
    if (m_pInterpWorker) {
        m_pInterpWorker->setAnnotationInfoLeft(vecLabelIds, lLabels, vecVertNo);
    }
}

//=============================================================================================================

void SourceStream::setAnnotationInfoRight(const Eigen::VectorXi& vecLabelIds,
                                          const std::vector<mne::Label>& lLabels,
                                          const Eigen::VectorXi& vecVertNo)
{
    if (m_pInterpWorker) {
        m_pInterpWorker->setAnnotationInfoRight(vecLabelIds, lLabels, vecVertNo);
    }
}


//=============================================================================================================

void SourceStream::setNewSmoothedDataAvailableCallback(std::function<void(const std::vector<uint32_t>&, const std::vector<uint32_t>&)> callback)
{
    m_newSmoothedDataAvailableCallback = std::move(callback);
}

//=============================================================================================================

void SourceStream::setNewRawDataAvailableCallback(std::function<void(const Eigen::VectorXd&, const Eigen::VectorXd&)> callback)
{
    m_newRawDataAvailableCallback = std::move(callback);
}

//=============================================================================================================

void SourceStream::setNewInterpolationMatrixLeftAvailableCallback(std::function<void(std::shared_ptr<Eigen::SparseMatrix<float>>)> callback)
{
    m_newInterpolationMatrixLeftAvailableCallback = std::move(callback);
}

//=============================================================================================================

void SourceStream::setNewInterpolationMatrixRightAvailableCallback(std::function<void(std::shared_ptr<Eigen::SparseMatrix<float>>)> callback)
{
    m_newInterpolationMatrixRightAvailableCallback = std::move(callback);
}

} // namespace mne::viz
