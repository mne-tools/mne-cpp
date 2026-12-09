//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     simulate.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Simulation utilities implementation.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "simulate.h"
#include <mne/base/placement_issue.h>

#include <mne/base/log.h>
#include <mne/inv/source_estimate.h>
#include <mne/inv/inv_convenience.h>
#include <mne/core/evoked.h>
#include <mne/core/info.h>
#include <mne/core/covariance.h>
#include <mne/fwd/forward.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>
#include <cmath>
#include <random>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE FUNCTIONS
//=============================================================================================================

SourceEstimate mne::simulate_stc(
    const VectorXi& activeVertices,
    const VectorXi& allVertices,
    const SimulateSTCParams& params)
{
    const int nAll = static_cast<int>(allVertices.size());
    const int nActive = static_cast<int>(activeVertices.size());
    const float tstep = 1.0f / params.sfreq;
    const int nTimes = static_cast<int>(params.duration * params.sfreq);

    if (nTimes <= 0 || nAll <= 0) {
        Log::warning("[simulate_stc] Invalid parameters.");
        return SourceEstimate();
    }

    // Build mapping: active vertex -> row in allVertices
    std::vector<int> activeRows;
    for (int a = 0; a < nActive; ++a) {
        bool found = false;
        for (int v = 0; v < nAll; ++v) {
            if (allVertices(v) == activeVertices(a)) {
                activeRows.push_back(v);
                found = true;
                break;
            }
        }
        if (!found) {
            Log::warning("{} [simulate_stc] Active vertex {} not in allVertices.", mne::placement_issue_tag(mne::PlacementIssue::VertexNotInSourceSpace), activeVertices(a));
            return SourceEstimate();
        }
    }

    // Generate Gaussian-envelope waveforms for each active source
    MatrixXd data = MatrixXd::Zero(nAll, nTimes);

    std::mt19937 gen(params.seed);
    std::uniform_real_distribution<double> timeDist(0.2, 0.8);

    for (int a = 0; a < nActive; ++a) {
        // Center the Gaussian at a random fraction of the duration
        double centerFrac = timeDist(gen);
        double centerSample = centerFrac * nTimes;
        double sigma = nTimes * 0.1; // 10% of duration

        for (int t = 0; t < nTimes; ++t) {
            double exponent = -0.5 * std::pow((t - centerSample) / sigma, 2.0);
            data(activeRows[a], t) = std::exp(exponent);
        }
    }

    return SourceEstimate(data, allVertices, params.tmin, tstep);
}

//=============================================================================================================

SourceEstimate mne::simulate_stc_from_waveforms(
    const MatrixXd& waveforms,
    const VectorXi& activeVertices,
    const VectorXi& allVertices,
    float tmin,
    float tstep)
{
    const int nAll = static_cast<int>(allVertices.size());
    const int nActive = static_cast<int>(activeVertices.size());
    const int nTimes = static_cast<int>(waveforms.cols());

    if (waveforms.rows() != nActive) {
        Log::warning("[simulate_stc_from_waveforms] waveforms.rows() != activeVertices.size()");
        return SourceEstimate();
    }

    MatrixXd data = MatrixXd::Zero(nAll, nTimes);

    for (int a = 0; a < nActive; ++a) {
        for (int v = 0; v < nAll; ++v) {
            if (allVertices(v) == activeVertices(a)) {
                data.row(v) = waveforms.row(a);
                break;
            }
        }
    }

    return SourceEstimate(data, allVertices, tmin, tstep);
}

//=============================================================================================================

Evoked mne::simulate_evoked(
    const Forward& fwd,
    const SourceEstimate& stc,
    const Info& info,
    const Covariance& noiseCov,
    int nave,
    int seed)
{
    // First generate noiseless data
    Evoked evoked = simulate_evoked_noiseless(fwd, stc, info);

    if (evoked.data.size() == 0)
        return evoked;

    const int nChan = static_cast<int>(evoked.data.rows());
    const int nTimes = static_cast<int>(evoked.data.cols());

    // Add noise from covariance
    if (noiseCov.data.size() > 0) {
        // Coloured like mne.simulation.simulate_evoked: the colourer of the prepared covariance (SSP applied,
        // MEG and EEG decomposed separately), so the noise has no MEG-EEG covariance; divided by sqrt(nave).
        const Covariance prepared = noiseCov.prepare_noise_cov(evoked.info, evoked.info.ch_names);
        if (prepared.eig.size() != nChan) {
            Log::warning("[simulate_evoked] Noise covariance does not cover the forward channels.");
            return evoked;
        }
        const MatrixXd sqrtCov = prepared.eigvec.transpose() * prepared.eig.cwiseMax(0.0).cwiseSqrt().asDiagonal();

        std::mt19937 gen(seed);
        std::normal_distribution<double> dist(0.0, 1.0);

        MatrixXd noise(nChan, nTimes);
        for (int i = 0; i < nChan; ++i) {
            for (int j = 0; j < nTimes; ++j) {
                noise(i, j) = dist(gen);
            }
        }

        double scaleFactor = 1.0 / std::sqrt(static_cast<double>(nave));
        evoked.data += sqrtCov * noise * scaleFactor;
    }

    evoked.nave = nave;
    return evoked;
}

//=============================================================================================================

Evoked mne::simulate_evoked_noiseless(
    const Forward& fwd,
    const SourceEstimate& stc,
    const Info& info)
{
    return mne::apply_forward(fwd, stc, info);
}
