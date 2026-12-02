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

#include <mne/base/log.h>
#include <mne/fwd/fwd_solution.h>
#include <mne/fs/freesurfer_surface_set.h>
#include <mne/core/info.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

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

//*******************************************************************************************************

void ConnectivityData::setNodePositions(const Info& fiffInfo,
                                        const RowVectorXi& picks)
{
    m_matNodePositions = MatrixX3f::Zero(picks.cols(), 3);

    for (int i = 0; i < picks.cols(); ++i) {
        const ChannelInfo& ch = fiffInfo.chs.at(picks(i));
        if (ch.kind == FIFFV_EEG_CH || ch.kind == FIFFV_MEG_CH) {
            m_matNodePositions.row(i) = ch.chpos.r0.transpose();
        }
    }
}

//*******************************************************************************************************

void ConnectivityData::setNodePositions(const FwdSolution& forwardSolution, const FreeSurferSurfaceSet& surfSet)
{
    //Generate node vertices
    MatrixX3f matNodeVertLeft, matNodeVertRight;

    if (forwardSolution.isClustered()) {
        auto* lhHemi = forwardSolution.src.hemisphereAt(0);
        auto* rhHemi = forwardSolution.src.hemisphereAt(1);
        matNodeVertLeft.resize(lhHemi->cluster_info.centroidVertno.size(), 3);
        for (int j = 0; j < matNodeVertLeft.rows(); ++j) {
            matNodeVertLeft.row(j) = surfSet[0].rr().row(lhHemi->cluster_info.centroidVertno.at(j)) - surfSet[0].offset().transpose();
        }

        matNodeVertRight.resize(rhHemi->cluster_info.centroidVertno.size(), 3);
        for (int j = 0; j < matNodeVertRight.rows(); ++j) {
            matNodeVertRight.row(j) = surfSet[1].rr().row(rhHemi->cluster_info.centroidVertno.at(j)) - surfSet[1].offset().transpose();
        }
    } else {
        matNodeVertLeft.resize(forwardSolution.src[0].vertno.rows(), 3);
        for (int j = 0; j < matNodeVertLeft.rows(); ++j) {
            matNodeVertLeft.row(j) = surfSet[0].rr().row(forwardSolution.src[0].vertno(j)) - surfSet[0].offset().transpose();
        }

        matNodeVertRight.resize(forwardSolution.src[1].vertno.rows(), 3);
        for (int j = 0; j < matNodeVertRight.rows(); ++j) {
            matNodeVertRight.row(j) = surfSet[1].rr().row(forwardSolution.src[1].vertno(j)) - surfSet[1].offset().transpose();
        }
    }

    m_matNodePositions.resize(matNodeVertLeft.rows() + matNodeVertRight.rows(), 3);
    m_matNodePositions << matNodeVertLeft, matNodeVertRight;
}

//*******************************************************************************************************

void ConnectivityData::setNodePositions(const MatrixX3f& matNodePositions)
{
    m_matNodePositions = matNodePositions;
}

//*******************************************************************************************************

const MatrixX3f& ConnectivityData::getNodePositions() const
{
    return m_matNodePositions;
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
