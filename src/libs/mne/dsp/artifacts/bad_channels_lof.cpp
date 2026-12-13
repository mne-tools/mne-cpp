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

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <set>
#include <string>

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

Expected<mne::StringList> mne::find_bad_channels_lof(const MatrixXd& data,
                                                     const Info& info,
                                                     const BadChannelsLOFParams& params,
                                                     VectorXd* scores)
{
    // Adapted from mne.preprocessing.find_bad_channels_lof (MNE-Python, BSD-3-Clause).
    if (data.rows() != info.nchan) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("find_bad_channels_lof: {} rows of data for {} channels", data.rows(), info.nchan)));
    }
    Expected<RowVectorXi> picks = info.pick(params.picks.empty() ? StringList{"data"} : params.picks, true);
    if (!picks) {
        return std::unexpected(picks.error());
    }
    std::set<std::string> types;
    for (Index k = 0; k < picks->size(); ++k) {
        types.insert(info.channel_type((*picks)(k)));
    }
    if (types.size() != 1) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("find_bad_channels_lof: need exactly one channel type in picks, got {}", types.size())));
    }
    if (picks->size() < 2) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "find_bad_channels_lof: fewer than two channels picked"));
    }

    MatrixXd picked(picks->size(), data.cols());
    for (Index k = 0; k < picks->size(); ++k) {
        picked.row(k) = data.row((*picks)(k));
    }
    // The time courses are the features, as LocalOutlierFactor(n_neighbors, metric="euclidean").fit_predict(data)
    const VectorXd lof = compute_lof_scores(picked, params.iNNeighbors);
    if (scores) {
        *scores = -lof;
    }

    StringList bads;
    for (Index k = 0; k < lof.size(); ++k) {
        if (lof(k) >= params.dThreshold) {
            bads.push_back(info.ch_names[static_cast<std::size_t>((*picks)(k))]);
        }
    }
    return bads;
}
