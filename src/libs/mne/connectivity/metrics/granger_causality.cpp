//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     granger_causality.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Implementation of @ref mne::GrangerCausality - spectral Granger Causality (Geweke 1982 formulation) between every ordered channel pair, computed from the shared @ref mne::MVARModel fit.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "granger_causality.h"

#include "mvar_model.h"
#include "../network/network_node.h"
#include "../network/network_edge.h"
#include "../network/connectivity_network.h"
#include "../connectivity_data.h"
#include <mne/base/log.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <complex>
#include <utility>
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

GrangerCausality::GrangerCausality()
{
}

//=============================================================================================================

ConnectivityNetwork GrangerCausality::calculate(ConnectivityData& connectivitySettings)
{
    ConnectivityNetwork finalNetwork("GC");

    if (connectivitySettings.empty()) {
        mne::Log::debug("GrangerCausality::calculate - Input data is empty");
        return finalNetwork;
    }

    finalNetwork.set_sampling_frequency(connectivitySettings.getSamplingFrequency());

    // All trials; averaging them first would fit their evoked part, not the process
    std::vector<MatrixXd> trials;
    trials.reserve(static_cast<std::size_t>(connectivitySettings.size()));
    for (int t = 0; t < connectivitySettings.size(); ++t) {
        trials.push_back(connectivitySettings.at(t).matData);
    }

    const int nCh = static_cast<int>(trials.front().rows());
    const int iNfft = connectivitySettings.getFFTSize();
    const int iNFreqs = static_cast<int>(std::floor(iNfft / 2.0)) + 1;

    finalNetwork.set_fft_size(iNFreqs);
    finalNetwork.set_used_freq_bins(iNFreqs);

    // Create nodes
    add_nodes(finalNetwork, nCh, connectivitySettings.getNodePositions());

    // Geweke's spectral GC of each pair from the bivariate MVAR model of its two channels, as
    // spectral_connectivity_epochs(method='gc') with one seed and one target:
    // GC_{j->i}(f) = ln( S_ii(f) / (S_ii(f) - gamma_ij * |H_ij(f)|^2) ), gamma_ij = Sigma_jj - Sigma_ij^2 / Sigma_ii
    const VectorXd vecFreqs = VectorXd::LinSpaced(iNFreqs, 0.0, 0.5);
    std::vector<MatrixXd> gc(static_cast<std::size_t>(nCh) * static_cast<std::size_t>(nCh));
    for (int a = 0; a < nCh; ++a) {
        for (int b = a + 1; b < nCh; ++b) {
            std::vector<MatrixXd> pairTrials;
            pairTrials.reserve(trials.size());
            for (const MatrixXd& trial : trials) {
                MatrixXd pair(2, trial.cols());
                pair.row(0) = trial.row(a);
                pair.row(1) = trial.row(b);
                pairTrials.push_back(std::move(pair));
            }
            MVARModel model;
            model.fit(pairTrials);
            const std::vector<MatrixXcd> vecH = model.transferFunction(vecFreqs);
            const std::vector<MatrixXcd> vecS = model.spectralMatrix(vecFreqs);
            const MatrixXd matSigma = model.noiseCov();
            // From channel j to channel i of the pair
            const auto geweke = [&](int i, int j) {
                MatrixXd matWeight(iNFreqs, 1);
                const double gammaIJ = matSigma(j, j) - (matSigma(i, j) * matSigma(i, j)) / matSigma(i, i);
                for (int fi = 0; fi < iNFreqs; ++fi) {
                    const double sII = vecS[fi](i, i).real();
                    const double denom = sII - gammaIJ * std::norm(vecH[fi](i, j));
                    matWeight(fi, 0) = (denom > 0.0 && sII > 0.0) ? std::log(sII / denom) : 0.0;
                }
                return matWeight;
            };
            gc[static_cast<std::size_t>(a) * nCh + b] = geweke(1, 0);
            gc[static_cast<std::size_t>(b) * nCh + a] = geweke(0, 1);
        }
    }

    // gc[j * nCh + i] is GC_{j->i}
    for (int i = 0; i < nCh; ++i) {
        for (int j = 0; j < nCh; ++j) {
            if (i != j) {
                finalNetwork.add_edge(NetworkEdge(j, i, std::move(gc[static_cast<std::size_t>(j) * nCh + i])));
            }
        }
    }

    return finalNetwork;
}
