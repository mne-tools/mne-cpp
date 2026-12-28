//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2016-2026 MNE-CPP Authors
 *
 * @file     overlap_add_filter.cpp
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Ruben Doerfel <doerfelruben@aol.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.3
 * @date     April, 2016
 * @brief    Filter definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "overlap_add_filter.h"

#include <mne/base/log.h>
#include <mne/base/thread_pool.h>
#include <mne/core/evoked.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/core/epochs.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>
#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL mne_dsp METHODS
//=============================================================================================================

bool mne::filter_file(const std::filesystem::path& path,
                      const std::shared_ptr<Raw>& pRaw,
                      int type,
                      double dCenterfreq,
                      double bandwidth,
                      double dTransition,
                      double dSFreq,
                      int iOrder,
                      int designMethod,
                      const RowVectorXi& vecPicks,
                      bool bUseThreads)
{
    // Normalize cut off frequencies to nyquist
    dCenterfreq = dCenterfreq / (dSFreq / 2.0);
    bandwidth = bandwidth / (dSFreq / 2.0);
    dTransition = dTransition / (dSFreq / 2.0);

    // create filter
    FilterKernel filter = FilterKernel("filter_kernel",
                                       type,
                                       iOrder,
                                       dCenterfreq,
                                       bandwidth,
                                       dTransition,
                                       dSFreq,
                                       designMethod);

    return filter_file(path,
                       pRaw,
                       filter,
                       vecPicks,
                       bUseThreads);
}

//=============================================================================================================

bool mne::filter_file(const std::filesystem::path& path,
                      const std::shared_ptr<Raw>& pRaw,
                      const FilterKernel& filterKernel,
                      const RowVectorXi& vecPicks,
                      bool bUseThreads)
{
    const int iOrder = filterKernel.filter_order();
    const fiff_int_t from = pRaw->first_samp;
    const fiff_int_t to = pRaw->last_samp;
    const std::int64_t samples = static_cast<std::int64_t>(to) - from + 1;
    if (iOrder <= 0 || samples < iOrder) {
        Log::warning("[filter_file] Cannot filter {} samples with {} taps.", samples, iOrder);
        return false;
    }

    RowVectorXd cals;
    auto outfid = FIFFStream::start_writing_raw(path, pRaw->info, cals);
    if (!outfid) {
        return false;
    }
    if (from != 0) {
        outfid->write_int(FIFF_FIRST_SAMPLE, &from);
    }

    MatrixXd matData, matDataOverlap, times;
    // Keep inclusive sample bounds in integers. Leave at least one kernel length for the last block.
    const std::int64_t blockSize = 2LL * iOrder;
    for (std::int64_t offset = 0; offset < samples;) {
        const auto remaining = samples - offset;
        const auto count = remaining <= blockSize ? remaining : std::min(blockSize, remaining - iOrder);
        const auto first = static_cast<fiff_int_t>(from + offset);
        offset += count;
        const auto last = static_cast<fiff_int_t>(from + offset - 1);
        if (!pRaw->read_raw_segment(matData, times, first, last) || matData.cols() != count) {
            Log::warning("[filter_file] Could not read samples {} through {}.", first, last);
            return false;
        }

        Log::info("Filtering and writing block {} to {}", first, last);

        matData = filter_data_block(matData,
                                    vecPicks,
                                    filterKernel,
                                    bUseThreads);

        // Column c holds sample first + c - delay. Flush exactly the delayed samples on the last block.
        const int delay = iOrder / 2;
        const int writeFrom = first == from ? delay : 0;
        const Index writeTo = matData.cols() - iOrder + (last == to ? delay : 0);
        if (first != from) {
            matData.block(0, 0, matData.rows(), iOrder) += matDataOverlap;
        }
        if (!outfid->write_raw_buffer(matData.middleCols(writeFrom, writeTo - writeFrom), cals)) {
            return false;
        }
        matDataOverlap = matData.rightCols(iOrder);
    }

    outfid->finish_writing_raw(&pRaw->annotations, pRaw->info.meas_date);

    return true;
}

//=============================================================================================================

MatrixXd mne::filter_data(const MatrixXd& matData,
                          int type,
                          double dCenterfreq,
                          double bandwidth,
                          double dTransition,
                          double dSFreq,
                          int iOrder,
                          int designMethod,
                          const RowVectorXi& vecPicks,
                          bool bUseThreads,
                          bool bKeepOverhead)
{
    // Check for size of data
    if (matData.cols() < iOrder) {
        Log::warning("[filter_data] Filter length/order is bigger than data length. Returning.");
        return matData;
    }

    // Normalize cut off frequencies to nyquist
    dCenterfreq = dCenterfreq / (dSFreq / 2.0);
    bandwidth = bandwidth / (dSFreq / 2.0);
    dTransition = dTransition / (dSFreq / 2.0);

    // create filter
    FilterKernel filter = FilterKernel("filter_kernel",
                                       type,
                                       iOrder,
                                       dCenterfreq,
                                       bandwidth,
                                       dTransition,
                                       dSFreq,
                                       designMethod);

    return filter_data(matData,
                       filter,
                       vecPicks,
                       bUseThreads,
                       bKeepOverhead);
}

//=============================================================================================================

MatrixXd mne::filter_data(const MatrixXd& matData,
                          const FilterKernel& filterKernel,
                          const RowVectorXi& vecPicks,
                          bool bUseThreads,
                          bool bKeepOverhead)
{
    int iOrder = filterKernel.filter_order();

    // Check for size of data
    if (matData.cols() < iOrder) {
        Log::warning("[filter_data] Filter length/order is bigger than data length. Returning.");
        return matData;
    }

    // Create output matrix with size of input matrix
    MatrixXd matDataOut(matData.rows(), matData.cols() + iOrder);
    matDataOut.setZero();
    MatrixXd sliceFiltered;

    // slice input data into data junks with proper length so that the slices are always >= the filter order
    float fFactor = 2.0f;
    int iSize = fFactor * iOrder;
    int residual = matData.cols() % iSize;
    while (residual < iOrder) {
        fFactor = fFactor - 0.1f;
        iSize = fFactor * iOrder;
        residual = matData.cols() % iSize;

        if (iSize < iOrder) {
            iSize = matData.cols();
            break;
        }
    }

    if (matData.cols() > iSize) {
        int from = 0;
        const int numSlices = static_cast<int>((matData.cols() + iSize - 1) / iSize);

        for (int i = 0; i < numSlices; i++) {
            if (i == numSlices - 1) {
                //catch the last one that might be shorter than the other blocks
                iSize = matData.cols() - (iSize * (numSlices - 1));
            }

            // Filter the data block. This will return data with a fitler delay of iOrder/2 in front and back
            sliceFiltered = filter_data_block(matData.block(0, from, matData.rows(), iSize),
                                              vecPicks,
                                              filterKernel,
                                              bUseThreads);

            // Perform overlap add
            if (i == 0) {
                matDataOut.block(0, 0, matData.rows(), sliceFiltered.cols()) += sliceFiltered;
            } else {
                matDataOut.block(0, from, matData.rows(), sliceFiltered.cols()) += sliceFiltered;
            }

            from += iSize;
        }
    } else {
        matDataOut = filter_data_block(matData,
                                       vecPicks,
                                       filterKernel,
                                       bUseThreads);
    }

    if (bKeepOverhead) {
        return matDataOut;
    } else {
        return matDataOut.block(0, iOrder / 2, matDataOut.rows(), matData.cols());
    }
}

//=============================================================================================================

MatrixXd mne::filter_data_block(const MatrixXd& matData,
                                const RowVectorXi& vecPicks,
                                const FilterKernel& filterKernel,
                                bool bUseThreads)
{
    int iOrder = filterKernel.filter_order();

    // Check for size of data
    if (matData.cols() < iOrder) {
        Log::warning("[filter_data_block] Filter length/order is bigger than data length. Returning.");
        return matData;
    }

    // Setup filters to the correct length, so we do not have to do this everytime we call the FFT filter function
    FilterKernel filterKernelSetup = filterKernel;
    filterKernelSetup.prepare_filter(matData.cols());

    RowVectorXi vecPicksNew = vecPicks;
    if (vecPicksNew.cols() == 0) {
        vecPicksNew = RowVectorXi::LinSpaced(matData.rows(), 0, matData.rows() - 1);
    }

    // Channels that are not filtered are delayed by half the filter order like the filtered ones
    MatrixXd matDataOut = MatrixXd::Zero(matData.rows(), matData.cols() + iOrder);
    matDataOut.middleCols(iOrder / 2, matData.cols()) = matData;

    const Index channels = vecPicksNew.cols();
    ThreadPool& pool = ThreadPool::global();
    const Index chunks = bUseThreads ? std::min<Index>(channels, static_cast<Index>(pool.thread_count()) + 1) : 1;
    auto filterChunk = [&](std::size_t chunk) {
        // Each chunk filters with its own kernel, whose FFT buffers are not shared
        FilterKernel kernel = filterKernelSetup;
        RowVectorXd row;
        for (Index i = channels * static_cast<Index>(chunk) / chunks; i < channels * (static_cast<Index>(chunk) + 1) / chunks; ++i) {
            row = matData.row(vecPicksNew[i]);
            kernel.apply_fft_filter(row, true);
            matDataOut.row(vecPicksNew[i]) = row;
        }
    };
    if (chunks > 1) {
        pool.parallel_for(0, static_cast<std::size_t>(chunks), filterChunk);
    } else if (channels > 0) {
        filterChunk(0);
    }

    return matDataOut;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

MatrixXd OverlapAddFilter::calculate(const MatrixXd& matData,
                                     int type,
                                     double dCenterfreq,
                                     double bandwidth,
                                     double dTransition,
                                     double dSFreq,
                                     int iOrder,
                                     int designMethod,
                                     const RowVectorXi& vecPicks,
                                     bool bFilterEnd,
                                     bool bUseThreads,
                                     bool bKeepOverhead)
{
    // Check for size of data
    if (matData.cols() < iOrder) {
        Log::warning("[OverlapAddFilter::calculate] Filter length/order is bigger than data length. Returning.");
        return matData;
    }

    // Normalize cut off frequencies to nyquist
    dCenterfreq = dCenterfreq / (dSFreq / 2.0);
    bandwidth = bandwidth / (dSFreq / 2.0);
    dTransition = dTransition / (dSFreq / 2.0);

    // create filter
    FilterKernel filter = FilterKernel("filter_kernel",
                                       type,
                                       iOrder,
                                       dCenterfreq,
                                       bandwidth,
                                       dTransition,
                                       dSFreq,
                                       designMethod);

    return calculate(matData,
                     filter,
                     vecPicks,
                     bFilterEnd,
                     bUseThreads,
                     bKeepOverhead);
}

//=============================================================================================================

MatrixXd OverlapAddFilter::calculate(const MatrixXd& matData,
                                     const FilterKernel& filterKernel,
                                     const RowVectorXi& vecPicks,
                                     bool bFilterEnd,
                                     bool bUseThreads,
                                     bool bKeepOverhead)
{
    int iOrder = filterKernel.filter_order();

    // Check for size of data
    if (matData.cols() < iOrder) {
        Log::warning("[OverlapAddFilter::calculate] Filter length/order is bigger than data length. Returning.");
        return matData;
    }

    // Init overlaps from last block
    if (m_matOverlapBack.cols() != iOrder || m_matOverlapBack.rows() < matData.rows()) {
        m_matOverlapBack.resize(matData.rows(), iOrder);
        m_matOverlapBack.setZero();
    }

    if (m_matOverlapFront.cols() != iOrder || m_matOverlapFront.rows() < matData.rows()) {
        m_matOverlapFront.resize(matData.rows(), iOrder);
        m_matOverlapFront.setZero();
    }

    // Create output matrix with size of input matrix
    MatrixXd matDataOut(matData.rows(), matData.cols() + iOrder);
    matDataOut.setZero();
    MatrixXd sliceFiltered;

    // slice input data into data junks with proper length so that the slices are always >= the filter order
    float fFactor = 2.0f;
    int iSize = fFactor * iOrder;
    int residual = matData.cols() % iSize;
    while (residual < iOrder) {
        fFactor = fFactor - 0.1f;
        iSize = fFactor * iOrder;
        residual = matData.cols() % iSize;

        if (iSize < iOrder) {
            iSize = matData.cols();
            break;
        }
    }

    if (matData.cols() > iSize) {
        int from = 0;
        const int numSlices = static_cast<int>((matData.cols() + iSize - 1) / iSize);

        for (int i = 0; i < numSlices; i++) {
            if (i == numSlices - 1) {
                //catch the last one that might be shorter than the other blocks
                iSize = matData.cols() - (iSize * (numSlices - 1));
            }

            // Filter the data block. This will return data with a fitler delay of iOrder/2 in front and back
            sliceFiltered = filter_data_block(matData.block(0, from, matData.rows(), iSize),
                                              vecPicks,
                                              filterKernel,
                                              bUseThreads);

            if (i == 0) {
                matDataOut.block(0, 0, matData.rows(), sliceFiltered.cols()) += sliceFiltered;
            } else {
                matDataOut.block(0, from, matData.rows(), sliceFiltered.cols()) += sliceFiltered;
            }

            if (bFilterEnd && (i == 0)) {
                matDataOut.block(0, 0, matDataOut.rows(), iOrder) += m_matOverlapBack;
            } else if (!bFilterEnd && (i == numSlices - 1)) {
                matDataOut.block(0, matDataOut.cols() - iOrder, matDataOut.rows(), iOrder) += m_matOverlapFront;
            }

            from += iSize;
        }
    } else {
        matDataOut = filter_data_block(matData,
                                       vecPicks,
                                       filterKernel,
                                       bUseThreads);

        if (bFilterEnd) {
            matDataOut.block(0, 0, matDataOut.rows(), iOrder) += m_matOverlapBack;
        } else {
            matDataOut.block(0, matDataOut.cols() - iOrder, matDataOut.rows(), iOrder) += m_matOverlapFront;
        }
    }

    // Refresh the overlap matrix with the new calculated filtered data
    m_matOverlapBack = matDataOut.block(0, matDataOut.cols() - iOrder, matDataOut.rows(), iOrder);
    m_matOverlapFront = matDataOut.block(0, 0, matDataOut.rows(), iOrder);

    if (bKeepOverhead) {
        return matDataOut;
    } else {
        // Emit the completed side only. When prepending, the head still needs the preceding block's tail.
        return matDataOut.middleCols(bFilterEnd ? 0 : iOrder, matData.cols());
    }
}

//=============================================================================================================

void OverlapAddFilter::reset()
{
    m_matOverlapBack.resize(0, 0);
    m_matOverlapFront.resize(0, 0);
}

//=============================================================================================================

Evoked mne::compute_filtered_average(const Raw& raw,
                                     const MatrixXi& matEvents,
                                     float fTMinS,
                                     float fTMaxS,
                                     int eventType,
                                     bool bApplyBaseline,
                                     float fTBaselineFromS,
                                     float fTBaselineToS,
                                     const std::map<std::string, double>& mapReject,
                                     const FilterKernel& filterKernel,
                                     const StringList& lExcludeChs,
                                     const RowVectorXi& picks)
{
    Epochs lstEpochDataList;
    if (matEvents.cols() != 3 || !(raw.info.sfreq > 0) || !std::isfinite(raw.info.sfreq) || fTMinS > fTMaxS || filterKernel.filter_order() <= 0) {
        return {};
    }
    // Round half-samples to the even index, as in mne.Epochs, before deriving the baseline and output clock.
    const auto start = std::nearbyint(static_cast<double>(fTMinS) * raw.info.sfreq);
    const auto stop = std::nearbyint(static_cast<double>(fTMaxS) * raw.info.sfreq);
    if (!std::isfinite(start) || !std::isfinite(stop) || start < std::numeric_limits<fiff_int_t>::min() || stop > std::numeric_limits<fiff_int_t>::max()) {
        return {};
    }
    const auto first = static_cast<fiff_int_t>(start);
    const auto last = static_cast<fiff_int_t>(stop);

    // Select the desired events
    int count = 0;
    MatrixXi selected = MatrixXi::Zero(1, matEvents.rows());
    for (int p = 0; p < matEvents.rows(); ++p) {
        if (matEvents(p, 1) == 0 && matEvents(p, 2) == eventType) {
            selected(0, count) = p;
            ++count;
        }
    }
    selected.conservativeResize(1, count);
    if (count > 0) {
        Log::info("[mne::compute_filtered_average] {} matching events found", count);
    }

    // If picks are empty, pick all
    RowVectorXi picksNew = picks;
    if (picks.cols() <= 0) {
        picksNew.resize(raw.info.chs.size());
        for (int i = 0; i < std::ssize(raw.info.chs); ++i) {
            picksNew(i) = i;
        }
    }

    if (picksNew.size() == 0 || picksNew.minCoeff() < 0 || picksNew.maxCoeff() >= std::ssize(raw.info.chs)) {
        return {};
    }
    const Info selectedInfo = raw.info.pick_info(picksNew);
    const int delay = filterKernel.filter_order() / 2;
    fiff_int_t dropCount = 0;
    MatrixXd timesDummy;

    for (int p = 0; p < count; ++p) {
        const auto event_samp = matEvents(selected(p), 0);
        const std::int64_t from = static_cast<std::int64_t>(event_samp) + first;
        const std::int64_t to = static_cast<std::int64_t>(event_samp) + last;
        if (from < raw.first_samp || to > raw.last_samp || from > to) {
            continue;
        }
        const auto readFrom = static_cast<fiff_int_t>(std::max<std::int64_t>(raw.first_samp, from - delay));
        const auto readTo = static_cast<fiff_int_t>(std::min<std::int64_t>(raw.last_samp, to + delay));
        auto epoch = std::make_shared<EpochData>();
        if (!raw.read_raw_segment(epoch->data, timesDummy, readFrom, readTo, picksNew) || epoch->data.rows() != picksNew.size() ||
            epoch->data.cols() != static_cast<std::int64_t>(readTo) - readFrom + 1) {
            Log::warning("[mne::compute_filtered_average] Could not read samples {} through {}.", readFrom, readTo);
            continue;
        }

        // filter_data zero-extends at the recording edges but requires at least one kernel length.
        const Index missing = filterKernel.filter_order() - epoch->data.cols();
        if (missing > 0) {
            epoch->data.conservativeResize(NoChange, filterKernel.filter_order());
            epoch->data.rightCols(missing).setZero();
        }
        epoch->data = mne::filter_data(epoch->data, filterKernel).middleCols(from - readFrom, to - from + 1);
        epoch->event = eventType;
        epoch->eventSample = event_samp;
        epoch->tmin = static_cast<float>(first) / selectedInfo.sfreq;
        epoch->tmax = static_cast<float>(last) / selectedInfo.sfreq;
        epoch->bReject = Epochs::checkForArtifact(epoch->data, selectedInfo, mapReject, lExcludeChs);
        if (epoch->bReject) {
            ++dropCount;
        }
        lstEpochDataList.push_back(std::move(epoch));
    }

    Log::info("[Epochs::readEpochs] Read a total of {} epochs of type {} and marked {} for rejection.", lstEpochDataList.size(), eventType, dropCount);

    if (bApplyBaseline) {
        std::pair<float, float> baselinePair(fTBaselineFromS, fTBaselineToS);
        lstEpochDataList.applyBaselineCorrection(baselinePair);
    }

    if (!mapReject.empty()) {
        lstEpochDataList.dropRejected();
    }

    if (lstEpochDataList.empty())
        return Evoked();

    Evoked evoked = lstEpochDataList.average(selectedInfo, first, last);
    evoked.baseline = bApplyBaseline ? std::pair(fTBaselineFromS, fTBaselineToS) : std::pair(0.0f, 0.0f);
    return evoked;
}
