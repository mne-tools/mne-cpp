//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2018-2026 MNE-CPP Authors
 *
 * @file     cross_correlation.cpp
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.0
 * @date     January 2018
 * @brief    Implementation of @ref mne::CrossCorrelation - the peak absolute normalised cross-correlation of every channel pair, the mean over the trials.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "cross_correlation.h"

#include "../network/network_node.h"
#include "../network/network_edge.h"
#include "../network/connectivity_network.h"
#include <mne/base/thread_pool.h>
#include <mne/base/log.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <unsupported/Eigen/FFT>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

CrossCorrelation::CrossCorrelation()
{
}

//=============================================================================================================

ConnectivityNetwork CrossCorrelation::calculate(ConnectivityData& connectivitySettings)
{
    ConnectivityNetwork finalNetwork("XCOR");

    if (connectivitySettings.empty()) {
        Log::debug("CrossCorrelation::calculate - Input data is empty");
        return finalNetwork;
    }

    finalNetwork.set_sampling_frequency(connectivitySettings.getSamplingFrequency());

    const int rows = static_cast<int>(connectivitySettings.at(0).matData.rows());
    add_nodes(finalNetwork, rows, connectivitySettings.getNodePositions());

    const std::vector<MatrixXd> trialMatrices = ThreadPool::global().parallel_map(connectivitySettings.getTrialData(), compute);
    MatrixXd matDist = MatrixXd::Zero(rows, rows);
    for (const MatrixXd& trialMatrix : trialMatrices) {
        matDist += trialMatrix;
    }
    matDist /= static_cast<double>(connectivitySettings.size());

    for (int i = 0; i < matDist.rows(); ++i) {
        for (int j = i; j < matDist.cols(); ++j) {
            finalNetwork.add_edge(NetworkEdge(i, j, MatrixXd::Constant(1, 1, matDist(i, j))));
        }
    }
    return finalNetwork;
}

//=============================================================================================================

MatrixXd CrossCorrelation::compute(const ConnectivityData::IntermediateTrialData& inputData)
{
    const Index rows = inputData.matData.rows();
    const Index samples = inputData.matData.cols();
    MatrixXd peaks = MatrixXd::Zero(rows, rows);
    if (rows == 0 || samples == 0) {
        return peaks;
    }
    // Zero padded to at least 2 n - 1 samples: the circular correlation of the spectra is the linear one at every lag
    Index nfft = 1;
    while (nfft < 2 * samples - 1) {
        nfft *= 2;
    }
    FFT<double> fft;
    fft.SetFlag(fft.HalfSpectrum);
    std::vector<VectorXcd> spectra(static_cast<std::size_t>(rows));
    VectorXd norms(rows);
    VectorXd padded = VectorXd::Zero(nfft);
    for (Index i = 0; i < rows; ++i) {
        padded.head(samples) = (inputData.matData.row(i).array() - inputData.matData.row(i).mean()).matrix().transpose();
        norms(i) = padded.head(samples).norm();
        fft.fwd(spectra[static_cast<std::size_t>(i)], padded);
    }
    VectorXd lags;
    for (Index i = 0; i < rows; ++i) {
        for (Index j = i; j < rows; ++j) {
            const double denom = norms(i) * norms(j);
            if (!(denom > 0.0)) {
                continue;
            }
            const VectorXcd cross = spectra[static_cast<std::size_t>(i)].cwiseProduct(spectra[static_cast<std::size_t>(j)].conjugate());
            fft.inv(lags, cross, nfft);
            peaks(i, j) = lags.cwiseAbs().maxCoeff() / denom;
            peaks(j, i) = peaks(i, j);
        }
    }
    return peaks;
}
