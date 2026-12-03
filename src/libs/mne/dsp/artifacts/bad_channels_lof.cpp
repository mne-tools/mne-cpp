//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bad_channels_lof.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    LOF-based bad channel detection implementation.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bad_channels_lof.h"

#include <mne/core/info.h>
#include <mne/core/channel_info.h>
#include <mne/io/fiff/fiff_constants.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <numeric>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE FUNCTIONS
//=============================================================================================================

VectorXd mne::compute_lof_scores(const MatrixXd& features, int k)
{
    return local_outlier_factor(features, k);
}

//=============================================================================================================

mne::StringList mne::find_bad_channels_lof(const MatrixXd& data,
                                           const Info& info,
                                           const BadChannelsLOFParams& params)
{
    // Select channel indices based on type filter
    std::vector<int> chIdx;
    for (int i = 0; i < std::ssize(info.chs); ++i) {
        if (params.bMegOnly && info.chs[i].kind != FIFFV_MEG_CH)
            continue;
        if (params.bEegOnly && info.chs[i].kind != FIFFV_EEG_CH)
            continue;
        if (!params.bMegOnly && !params.bEegOnly) {
            if (info.chs[i].kind != FIFFV_MEG_CH && info.chs[i].kind != FIFFV_EEG_CH)
                continue;
        }
        chIdx.push_back(i);
    }

    const int nCh = static_cast<int>(chIdx.size());
    if (nCh < 3) {
        return StringList();
    }

    // Compute features: [std_dev, kurtosis, max_abs]
    const int nFeatures = 3;
    MatrixXd features(nCh, nFeatures);

    for (int i = 0; i < nCh; ++i) {
        const RowVectorXd row = data.row(chIdx[i]);
        const int nTimes = static_cast<int>(row.size());
        const double mean = row.mean();

        // Standard deviation
        double variance = (row.array() - mean).square().sum() / static_cast<double>(nTimes);
        double stdDev = std::sqrt(variance);
        features(i, 0) = stdDev;

        // Kurtosis (excess)
        double m4 = (row.array() - mean).pow(4.0).sum() / static_cast<double>(nTimes);
        double kurt = (variance > 1e-30) ? m4 / (variance * variance) - 3.0 : 0.0;
        features(i, 1) = kurt;

        // Max absolute value
        features(i, 2) = row.array().abs().maxCoeff();
    }

    // Normalise features to zero mean, unit variance
    for (int f = 0; f < nFeatures; ++f) {
        double fMean = features.col(f).mean();
        double fStd = std::sqrt((features.col(f).array() - fMean).square().mean());
        if (fStd > 1e-30) {
            features.col(f) = (features.col(f).array() - fMean) / fStd;
        }
    }

    // Compute LOF scores
    int k = std::min(params.iNNeighbors, nCh - 1);
    VectorXd lof = compute_lof_scores(features, k);

    // Flag channels above threshold
    StringList badChannels;
    for (int i = 0; i < nCh; ++i) {
        if (lof(i) > params.dThreshold) {
            badChannels.push_back(info.ch_names[chIdx[i]]);
        }
    }

    return badChannels;
}
