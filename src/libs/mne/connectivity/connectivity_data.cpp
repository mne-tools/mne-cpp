//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     connectivity_data.cpp
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.0
 * @date     March 2017
 * @brief    Implementation of @ref mne::ConnectivityData - the input/parameter container shared by every functional-connectivity metric in @c mne_connectivity.
 *
 * Defines the trial append/clear/remove bookkeeping, the lazy invalidation
 * of the cached per-trial DPSS spectra and cross-spectral sums when the
 * sampling frequency / FFT length / window type change, and the three
 * node-position constructors (from a @c Info channel set, from a
 * forward solution + @c FreeSurferSurfaceSet pair, or from a raw 3D matrix).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "connectivity_data.h"
#include <mne/base/placement_issue.h>

#include <mne/base/error.h>
#include <mne/base/log.h>
#include <mne/fwd/forward.h>
#include <mne/fs/freesurfer_surface_set.h>
#include <mne/core/info.h>
#include <mne/core/constants.h>
#include <mne/core/transform.h>
#include <mne/math/multitaper.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <vector>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

namespace
{

// Each pair of a trial is taken out of the matching running sum, as long as both have the same length
template<typename T>
void subtractPairs(std::vector<std::pair<int, T>>& sums, const std::vector<std::pair<int, T>>& trial, int rows)
{
    if (sums.size() != trial.size())
        return;
    for (int i = 0; i < rows && i < std::ssize(sums); ++i)
        sums[i].second -= trial.at(i).second;
}

// Removes the influence of one trial from the sums over all trials
void subtractFromSums(ConnectivityData::IntermediateSumData& sums, const ConnectivityData::IntermediateTrialData& trial)
{
    const int rows = static_cast<int>(trial.matData.rows());
    subtractPairs(sums.vecPairCsdSum, trial.vecPairCsd, rows);
    subtractPairs(sums.vecPairCsdNormalizedSum, trial.vecPairCsdNormalized, rows);
    subtractPairs(sums.vecPairCsdImagSignSum, trial.vecPairCsdImagSign, rows);
    subtractPairs(sums.vecPairCsdImagAbsSum, trial.vecPairCsdImagAbs, rows);
    subtractPairs(sums.vecPairCsdImagSqrdSum, trial.vecPairCsdImagSqrd, rows);

    if (sums.matPsdSum.rows() == trial.matPsd.rows() && sums.matPsdSum.cols() == trial.matPsd.cols())
        sums.matPsdSum -= trial.matPsd;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ConnectivityData::ConnectivityData()
: m_sWindowType("hanning")
, m_fSFreq(1000.0f)
, m_fFreqResolution(1.0f)
{
    m_iNfft = int(m_fSFreq / m_fFreqResolution);
}

//*******************************************************************************************************

void ConnectivityData::clearAllData()
{
    m_trialData.clear();

    clearIntermediateData();
}

//*******************************************************************************************************

void ConnectivityData::clearIntermediateData()
{
    for (int i = 0; i < std::ssize(m_trialData); ++i) {
        m_trialData[i].matPsd.resize(0, 0);
        m_trialData[i].vecPairCsd.clear();
        m_trialData[i].vecTapSpectra.clear();
        m_trialData[i].vecPairCsdNormalized.clear();
        m_trialData[i].vecPairCsdImagSign.clear();
        m_trialData[i].vecPairCsdImagAbs.clear();
        m_trialData[i].vecPairCsdImagSqrd.clear();
    }

    m_intermediateSumData.matPsdSum.resize(0, 0);
    m_intermediateSumData.vecPairCsdSum.clear();
    m_intermediateSumData.vecPairCsdNormalizedSum.clear();
    m_intermediateSumData.vecPairCsdImagSignSum.clear();
    m_intermediateSumData.vecPairCsdImagAbsSum.clear();
    m_intermediateSumData.vecPairCsdImagSqrdSum.clear();
}

//*******************************************************************************************************

void ConnectivityData::append(std::span<const MatrixXd> matInputData)
{
    m_trialData.reserve(m_trialData.size() + matInputData.size());
    for (const MatrixXd& trial : matInputData) {
        append(trial);
    }
}

//*******************************************************************************************************

void ConnectivityData::append(const MatrixXd& matInputData)
{
    ConnectivityData::IntermediateTrialData tempData;
    tempData.matData = matInputData;

    m_trialData.push_back(tempData);
}

//*******************************************************************************************************

void ConnectivityData::append(const ConnectivityData::IntermediateTrialData& inputData)
{
    m_trialData.push_back(inputData);
}

//*******************************************************************************************************

const ConnectivityData::IntermediateTrialData& ConnectivityData::at(int i) const
{
    return m_trialData.at(i);
}

//*******************************************************************************************************

int ConnectivityData::size() const
{
    return static_cast<int>(m_trialData.size());
}

//*******************************************************************************************************

bool ConnectivityData::empty() const
{
    return m_trialData.empty();
}

//*******************************************************************************************************

void ConnectivityData::removeFirst(int iAmount)
{
    if (m_trialData.empty()) {
        mne::Log::debug("ConnectivityData::removeFirst - No elements to delete. Returning.");
        return;
    }

    if (std::ssize(m_trialData) < iAmount) {
        mne::Log::debug("ConnectivityData::removeFirst - Not enough elements stored in list in order to delete them. Returning.");
        return;
    }

    for (int j = 0; j < iAmount; ++j) {
        subtractFromSums(m_intermediateSumData, m_trialData[j]);
    }
    m_trialData.erase(m_trialData.begin(), m_trialData.begin() + iAmount);
}

//*******************************************************************************************************

void ConnectivityData::removeLast(int iAmount)
{
    if (m_trialData.empty()) {
        mne::Log::debug("ConnectivityData::removeLast - No elements to delete. Returning.");
        return;
    }

    if (std::ssize(m_trialData) < iAmount) {
        mne::Log::debug("ConnectivityData::removeLast - Not enough elements stored in list in order to delete them. Returning.");
        return;
    }

    for (int j = 0; j < iAmount; ++j) {
        subtractFromSums(m_intermediateSumData, m_trialData.back());
        m_trialData.pop_back();
    }
}

//*******************************************************************************************************

void ConnectivityData::setConnectivityMethods(std::vector<std::string> sConnectivityMethods)
{
    m_sConnectivityMethods = std::move(sConnectivityMethods);
}

//*******************************************************************************************************

const std::vector<std::string>& ConnectivityData::getConnectivityMethods() const
{
    return m_sConnectivityMethods;
}

//*******************************************************************************************************

void ConnectivityData::setSamplingFrequency(int iSFreq)
{
    if (m_fSFreq == iSFreq) {
        return;
    }

    clearIntermediateData();

    m_fSFreq = iSFreq;

    if (m_fFreqResolution != 0.0f) {
        m_iNfft = int(m_fSFreq / m_fFreqResolution);
    }
}

//*******************************************************************************************************

int ConnectivityData::getSamplingFrequency() const
{
    return m_fSFreq;
}

//*******************************************************************************************************

void ConnectivityData::setFFTSize(int iNfft)
{
    if (iNfft == 0) {
        return;
    }

    clearIntermediateData();

    m_iNfft = iNfft;
    m_fFreqResolution = m_fSFreq / m_iNfft;
}

//*******************************************************************************************************

int ConnectivityData::getFFTSize() const
{
    return m_iNfft;
}

//=============================================================================================================

void ConnectivityData::set_frequency_bins(int start, int count)
{
    if (start != m_binStart || count != m_binCount) {
        clearIntermediateData();
        m_binStart = start;
        m_binCount = count;
    }
}

//=============================================================================================================

std::pair<int, int> ConnectivityData::frequency_bins() const
{
    const int bins = m_iNfft / 2 + 1;
    if (m_binStart < 0 || m_binCount <= 0 || m_binStart + m_binCount > bins) {
        return {0, bins};
    }
    return {m_binStart, m_binCount};
}

//=============================================================================================================

void ConnectivityData::set_keep_trial_data(bool keep)
{
    m_keepTrialData = keep;
}

//=============================================================================================================

bool ConnectivityData::keeps_trial_data() const
{
    return m_keepTrialData;
}

//*******************************************************************************************************

void ConnectivityData::setWindowType(std::string sWindowType)
{
    // Clear all intermediate data since this will have an effect on the frequency calculation
    clearIntermediateData();

    m_sWindowType = std::move(sWindowType);
}

//*******************************************************************************************************

const std::string& ConnectivityData::getWindowType() const
{
    return m_sWindowType;
}

//=============================================================================================================

void ConnectivityData::set_tapers(Eigen::MatrixXd tapers, Eigen::VectorXd weights)
{
    clearIntermediateData();
    m_tapers = {std::move(tapers), std::move(weights)};
}

//=============================================================================================================

std::pair<Eigen::MatrixXd, Eigen::VectorXd> ConnectivityData::tapers(int signal_length) const
{
    if (m_tapers.first.size() > 0 && m_tapers.first.cols() == signal_length && m_tapers.second.size() == m_tapers.first.rows()) {
        return m_tapers;
    }
    const auto [windows, weights] = Multitaper::generateTapers(signal_length, m_sWindowType);
    return {Eigen::Map<const MatrixXd>(windows.data_handle(), static_cast<Index>(windows.extent(0)), static_cast<Index>(windows.extent(1))),
            Eigen::Map<const VectorXd>(weights.data_handle(), static_cast<Index>(weights.size()))};
}

//*******************************************************************************************************

Expected<void> ConnectivityData::setNodePositions(const Info& fiffInfo,
                                                  const RowVectorXi& picks)
{
    // All nodes in head coordinates: MEG coils move there from the device
    MatrixX3f positions = MatrixX3f::Zero(picks.cols(), 3);
    for (int i = 0; i < picks.cols(); ++i) {
        if (picks(i) < 0 || picks(i) >= std::ssize(fiffInfo.chs)) {
            return fail(ErrorCode::InvalidArgument, "channel {} of {}", picks(i), fiffInfo.chs.size());
        }
        const ChannelInfo& ch = fiffInfo.chs.at(static_cast<std::size_t>(picks(i)));
        if (ch.kind != FIFFV_EEG_CH && ch.kind != FIFFV_MEG_CH) {
            continue;
        }
        Position position(ch.chpos.r0, ch.coord_frame);
        if (ch.coord_frame == FIFFV_COORD_DEVICE) {
            if (fiffInfo.dev_head_t.empty()) {
                return fail(ErrorCode::InvalidArgument, "{} ConnectivityData: {} is in device coordinates and the info has no device to head transform", placement_issue_tag(PlacementIssue::MissingTransform), ch.ch_name);
            }
            auto inHead = fiffInfo.dev_head_t.apply(position);
            if (!inHead) {
                return std::unexpected(inHead.error());
            }
            position = *inHead;
        }
        if (auto inHead = position.expect_frame(FIFFV_COORD_HEAD, std::format("ConnectivityData: channel {}", ch.ch_name)); !inHead) {
            return inHead;
        }
        positions.row(i) = position.r().transpose();
    }
    m_nodePositions = PositionSet(std::move(positions), FIFFV_COORD_HEAD);
    return {};
}

//*******************************************************************************************************

void ConnectivityData::setNodePositions(const Forward& forwardSolution, const FreeSurferSurfaceSet& surfSet)
{
    // Each node on the vertex of its source: the centroid of its cluster for a clustered forward solution
    Eigen::Index nodes = 0;
    for (int h = 0; h < forwardSolution.src.size(); ++h) {
        nodes += std::ssize(forwardSolution.src[h].vertno);
    }
    MatrixX3f positions(nodes, 3);
    Eigen::Index row = 0;
    for (int h = 0; h < forwardSolution.src.size(); ++h) {
        const SourceSpaceHemisphere* hemisphere = forwardSolution.src.hemisphereAt(h);
        if (!hemisphere || h >= surfSet.size()) {
            Log::warning("{} ConnectivityData: no surface for source space {}; the nodes have no positions", mne::placement_issue_tag(mne::PlacementIssue::SourceOffMesh), h);
            m_nodePositions = PositionSet(FIFFV_COORD_MRI);
            return;
        }
        const FreeSurferSurface& surface = surfSet[h];
        for (int k = 0; k < std::ssize(hemisphere->vertno); ++k, ++row) {
            const auto vertex = hemisphere->sourceVertex(SourceIndex(k));
            if (!vertex) {
                Log::warning("{} ConnectivityData: the nodes have no positions: {}", mne::placement_issue_tag(mne::PlacementIssue::SourceOffMesh), vertex.error().what());
                m_nodePositions = PositionSet(FIFFV_COORD_MRI);
                return;
            }
            if (vertex->value() >= surface.rr().rows()) {
                Log::warning("{} ConnectivityData: the nodes have no positions: vertex {} of source {} is not on the surface of {} vertices", mne::placement_issue_tag(mne::PlacementIssue::SourceOffMesh), *vertex, k, surface.rr().rows());
                m_nodePositions = PositionSet(FIFFV_COORD_MRI);
                return;
            }
            positions.row(row) = surface.rr().row(vertex->value()) - surface.offset().transpose();
        }
    }
    // FreeSurfer surfaces are in MRI (surface RAS) coordinates
    m_nodePositions = PositionSet(std::move(positions), FIFFV_COORD_MRI);
}

//*******************************************************************************************************

void ConnectivityData::setNodePositions(PositionSet nodePositions)
{
    m_nodePositions = std::move(nodePositions);
}

//*******************************************************************************************************

const PositionSet& ConnectivityData::getNodePositions() const
{
    return m_nodePositions;
}

//*******************************************************************************************************

std::vector<ConnectivityData::IntermediateTrialData>& ConnectivityData::getTrialData()
{
    return m_trialData;
}

//*******************************************************************************************************

ConnectivityData::IntermediateSumData& ConnectivityData::getIntermediateSumData()
{
    return m_intermediateSumData;
}
