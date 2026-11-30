//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_proj_compute.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    SSP projectors computed from raw and evoked data (mne.compute_proj_raw, mne.compute_proj_evoked).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fiff_proj_compute.h"

#include "fiff_evoked.h"
#include "fiff_raw_data.h"
#include <mne/base/log.h>
#include <mne/core/channel_name.h>
#include <mne/core/constants.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/SVD>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <iterator>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

/** Good gradiometer, magnetometer and EEG channel indices, in that order (mne "grad", "mag", "eeg"). */
std::array<std::vector<int>, 3> pcaChannelGroups(const FiffInfo& info)
{
    std::array<std::vector<int>, 3> groups;
    for (int k = 0; k < std::ssize(info.chs); ++k) {
        if (has_channel(info.bads, info.ch_names[k])) {
            continue;
        }
        if (info.chs[k].kind == FIFFV_MEG_CH) {
            groups[info.chs[k].unit == FIFF_UNIT_T ? 1 : 0].push_back(k);
        } else if (info.chs[k].kind == FIFFV_EEG_CH) {
            groups[2].push_back(k);
        }
    }
    return groups;
}

/**
 * Unprojected PCA projectors of data (channels x samples) restricted to chIdx: the first nVec left
 * singular vectors, i.e. eigenvectors of the uncentred second moment, padded to all channels.
 */
std::vector<Projection> pcaProjectors(const MatrixXd& data, const std::vector<int>& chIdx, const StringList& chNames,
                                      int nVec, const StringList& descs)
{
    std::vector<Projection> projs;
    if (nVec <= 0 || chIdx.empty()) {
        return projs;
    }
    MatrixXd sub(chIdx.size(), data.cols());
    for (int c = 0; c < std::ssize(chIdx); ++c) {
        sub.row(c) = data.row(chIdx[c]);
    }
    const JacobiSVD<MatrixXd> svd(sub, ComputeThinU);
    const int nComp = std::min(nVec, static_cast<int>(svd.matrixU().cols()));
    for (int v = 0; v < nComp; ++v) {
        Projection proj;
        proj.kind = FIFFV_PROJ_ITEM_FIELD;
        proj.active = false;
        proj.desc = descs[static_cast<std::size_t>(v)];
        proj.data.nrow = 1;
        proj.data.ncol = static_cast<int>(chNames.size());
        proj.data.col_names = chNames;
        proj.data.data = MatrixXd::Zero(1, chNames.size());
        for (int c = 0; c < std::ssize(chIdx); ++c) {
            proj.data.data(0, chIdx[c]) = svd.matrixU()(c, v);
        }
        projs.push_back(proj);
    }
    return projs;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::vector<Projection> mne::compute_proj_raw(const FiffRawData& raw,
                                              const MatrixXi& events,
                                              int eventCode,
                                              float tmin,
                                              float tmax,
                                              int nGrad,
                                              int nMag,
                                              int nEeg,
                                              const std::map<std::string, double>& mapReject)
{
    float sfreq = raw.info.sfreq;
    int nchan = raw.info.nchan;

    int minSamp = static_cast<int>(std::round(tmin * sfreq));
    int maxSamp = static_cast<int>(std::round(tmax * sfreq));
    int ns = maxSamp - minSamp + 1;

    if (ns <= 0) {
        Log::warning("[compute_proj_raw] Invalid time window.");
        return {};
    }

    // Collect matching epochs
    std::vector<MatrixXd> epochs;
    const auto reject = [&mapReject](const char* type) {
        const auto it = mapReject.find(type);
        return it == mapReject.end() ? 0.0 : it->second;
    };
    double gradReject = reject("grad");
    double magReject = reject("mag");
    double eegReject = reject("eeg");

    for (int k = 0; k < events.rows(); ++k) {
        if (events(k, 1) != 0 || events(k, 2) != eventCode)
            continue;

        int evSample = events(k, 0);
        int epochStart = evSample + minSamp;
        int epochEnd = evSample + maxSamp;

        if (epochStart < raw.first_samp || epochEnd > raw.last_samp)
            continue;

        MatrixXd epochData, epochTimes;
        if (!raw.read_raw_segment(epochData, epochTimes, epochStart, epochEnd))
            continue;

        // Simple peak-to-peak rejection
        bool ok = true;
        for (int c = 0; c < nchan && ok; ++c) {
            if (has_channel(raw.info.bads, raw.info.ch_names[c]))
                continue;
            double pp = epochData.row(c).maxCoeff() - epochData.row(c).minCoeff();
            if (raw.info.chs[c].kind == FIFFV_MEG_CH) {
                if (raw.info.chs[c].unit == FIFF_UNIT_T && magReject > 0 && pp > magReject)
                    ok = false;
                else if (raw.info.chs[c].unit != FIFF_UNIT_T && gradReject > 0 && pp > gradReject)
                    ok = false;
            } else if (raw.info.chs[c].kind == FIFFV_EEG_CH && eegReject > 0 && pp > eegReject) {
                ok = false;
            }
        }
        if (!ok)
            continue;

        epochs.push_back(epochData);
    }

    if (epochs.empty()) {
        Log::warning("[compute_proj_raw] No valid epochs found for event {}", eventCode);
        return {};
    }

    Log::info("[compute_proj_raw] {} epochs collected for event {}", epochs.size(), eventCode);

    // SVD of the uncentred data (MNE-C compute_cov_raw_epoch with remove_sample_mean = FALSE,
    // mne.compute_proj_epochs); removing the mean first yields a different subspace.
    MatrixXd data(nchan, epochs.size() * ns);
    for (int e = 0; e < std::ssize(epochs); ++e) {
        data.middleCols(e * ns, ns) = epochs[e];
    }
    const std::array<std::vector<int>, 3> groups = pcaChannelGroups(raw.info);
    const int nVec[3] = {nGrad, nMag, nEeg};
    const char* kinds[3] = {"grad", "mag", "eeg"};
    std::vector<Projection> projs;
    for (int g = 0; g < 3; ++g) {
        StringList descs;
        for (int v = 0; v < nVec[g]; ++v) {
            descs.push_back(std::format("PCA-{}-v{}", kinds[g], v + 1));
        }
        std::ranges::move(pcaProjectors(data, groups[g], raw.info.ch_names, nVec[g], descs), std::back_inserter(projs));
    }

    return projs;
}

//=============================================================================================================

std::vector<Projection> mne::compute_proj_evoked(const FiffEvoked& evoked, int nGrad, int nMag, int nEeg)
{
    if (evoked.data.cols() == 0 || evoked.times.size() == 0) {
        return {};
    }
    const std::string prefix = std::format("{:.3f}-{:.3f}", evoked.times(0), evoked.times(evoked.times.size() - 1));
    const std::array<std::vector<int>, 3> groups = pcaChannelGroups(evoked.info);
    const int nVec[3] = {nGrad, nMag, nEeg};
    const char* kinds[3] = {"planar", "axial", "eeg"};
    std::vector<Projection> projs;
    for (int g = 0; g < 3; ++g) {
        StringList descs;
        for (int v = 0; v < nVec[g]; ++v) {
            descs.push_back(std::format("{}-{}-PCA-{:02}", kinds[g], prefix, v + 1));
        }
        std::ranges::move(pcaProjectors(evoked.data, groups[g], evoked.info.ch_names, nVec[g], descs), std::back_inserter(projs));
    }
    return projs;
}
