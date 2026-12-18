//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     directed_transfer_function.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Implementation of @ref mne::DirectedTransferFunction - row-normalised |H(f)|^2 directional connectivity (Kaminski & Blinowska 1991), driven by the shared @ref mne::MVARModel fit.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "directed_transfer_function.h"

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

DirectedTransferFunction::DirectedTransferFunction()
{
}

//=============================================================================================================

ConnectivityNetwork DirectedTransferFunction::calculate(ConnectivityData& connectivitySettings)
{
    ConnectivityNetwork finalNetwork("DTF");

    if (connectivitySettings.empty()) {
        mne::Log::debug("DirectedTransferFunction::calculate - Input data is empty");
        return finalNetwork;
    }

    finalNetwork.set_sampling_frequency(connectivitySettings.getSamplingFrequency());

    // One MVAR model of all trials; averaging them first would fit their evoked part, not the process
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

    // Fit MVAR model
    MVARModel model;
    model.fit(trials);

    // Compute transfer function at normalized frequencies
    VectorXd vecFreqs = VectorXd::LinSpaced(iNFreqs, 0.0, 0.5);
    std::vector<MatrixXcd> vecH = model.transferFunction(vecFreqs);

    // Compute DTF: DTF_{ij}(f) = |H_{ij}(f)|^2 / sum_k |H_{ik}(f)|^2
    // (normalized per row i)
    for (int i = 0; i < nCh; ++i) {
        for (int j = 0; j < nCh; ++j) {
            MatrixXd matWeight(iNFreqs, 1);

            for (int fi = 0; fi < iNFreqs; ++fi) {
                // Row normalization: sum of |H_{ik}(f)|^2 over all k
                double rowNorm = 0.0;
                for (int k = 0; k < nCh; ++k) {
                    rowNorm += std::norm(vecH[fi](i, k));
                }

                if (rowNorm > 0.0) {
                    matWeight(fi, 0) = std::norm(vecH[fi](i, j)) / rowNorm;
                } else {
                    matWeight(fi, 0) = 0.0;
                }
            }

            finalNetwork.add_edge(NetworkEdge(j, i, std::move(matWeight)));
        }
    }

    return finalNetwork;
}
