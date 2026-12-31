//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bad_channels_maxwell.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     December 2026
 * @brief    Definition of BadChannelsMaxwell, adapted from mne.preprocessing.find_bad_channels_maxwell (MNE-Python,
 *           BSD-3-Clause).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bad_channels_maxwell.h"

#include <mne/base/log.h>
#include <mne/core/constants.h>
#include <mne/dsp/filter/fir_filter.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;
using Eigen::MatrixXd;
using Eigen::VectorXd;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Expected<BadChannelsMaxwell> BadChannelsMaxwell::find(const MatrixXd& matData, const Info& info, const BadChannelsMaxwellParams& params)
{
    if (matData.rows() != info.nchan) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("find_bad_channels_maxwell: {} rows of data for {} channels", matData.rows(), info.nchan)));
    }
    Expected<MaxwellFilter::Basis> initial = MaxwellFilter::computeBasis(info, params.maxwell);
    if (!initial) {
        return std::unexpected(initial.error());
    }
    const std::vector<int>& megPicks = initial->meg_picks;
    const Index nMeg = static_cast<Index>(megPicks.size());

    // The MEG channels low-passed as raw.filter(None, h_freq) unless the data are low-passed already
    MatrixXd data = matData;
    if (params.h_freq && !(info.lowpass > 0.0F && info.lowpass <= *params.h_freq)) {
        MatrixXd meg(nMeg, matData.cols());
        for (Index k = 0; k < nMeg; ++k) {
            meg.row(k) = matData.row(megPicks[static_cast<std::size_t>(k)]);
        }
        meg = FIRFilter::filterData(meg, info.sfreq, -1.0, *params.h_freq);
        for (Index k = 0; k < nMeg; ++k) {
            data.row(megPicks[static_cast<std::size_t>(k)]) = meg.row(k);
        }
    }

    // The chunks
    const Index n = data.cols();
    const Index step = static_cast<Index>(std::nearbyint(info.sfreq * params.duration));
    std::vector<Index> starts;
    std::vector<Index> stops;
    if (step > 0 && n >= step) {
        for (Index s = 0; s <= n - step; s += step) {
            starts.push_back(s);
            stops.push_back(s + step);
        }
        stops.back() = n;
    }
    const int minCount = std::min(params.min_count, static_cast<int>(starts.size()));

    BadChannelsMaxwell result;
    for (const int pick : megPicks) {
        result.ch_names.push_back(info.ch_names[static_cast<std::size_t>(pick)]);
    }
    result.bins.resize(static_cast<Index>(starts.size()), 2);
    result.scores_noisy = MatrixXd::Constant(nMeg, static_cast<Index>(starts.size()), std::numeric_limits<double>::quiet_NaN());
    result.scores_flat = result.scores_noisy;

    std::vector<Index> goodMeg;
    for (Index k = 0; k < nMeg; ++k) {
        if (initial->good_mask[static_cast<std::size_t>(k)]) {
            goodMeg.push_back(k);
        }
    }
    const Index flatStep = std::max<Index>(20, static_cast<Index>(30.0 * info.sfreq / 1000.0));
    std::map<std::string, int> noisyCount;
    std::map<std::string, int> flatCount;
    std::set<std::string> allFlats;
    for (std::size_t si = 0; si < starts.size(); ++si) {
        const Index length = stops[si] - starts[si];
        const MatrixXd chunk = data.middleCols(starts[si], length);
        result.bins(static_cast<Index>(si), 0) = static_cast<double>(starts[si]) / info.sfreq;
        result.bins(static_cast<Index>(si), 1) = static_cast<double>(starts[si] + length - 1) / info.sfreq;

        // Flat: the smallest standard deviation of the segments of flatStep samples
        const Index flatStop = length - length % flatStep;
        for (const Index k : goodMeg) {
            const ChannelInfo& ch = info.chs[static_cast<std::size_t>(megPicks[static_cast<std::size_t>(k)])];
            double smallest = std::numeric_limits<double>::infinity();
            for (Index s = 0; s + flatStep <= flatStop; s += flatStep) {
                const Eigen::ArrayXd segment = chunk.row(megPicks[static_cast<std::size_t>(k)]).segment(s, flatStep).transpose().array();
                smallest = std::min(smallest, std::sqrt((segment - segment.mean()).square().mean()));
            }
            result.scores_flat(k, static_cast<Index>(si)) = smallest;
            if (smallest < (ch.unit == FIFF_UNIT_T ? 1e-17 : 1e-15)) {
                ++flatCount[ch.ch_name];
                allFlats.insert(ch.ch_name);
            }
        }
        std::vector<Index> these;
        for (const Index k : goodMeg) {
            if (!allFlats.contains(info.ch_names[static_cast<std::size_t>(megPicks[static_cast<std::size_t>(k)])])) {
                these.push_back(k);
            }
        }
        if (these.empty()) {
            Log::warning("find_bad_channels_maxwell: all channels flat at {:.3f} s; every channel is marked as flat", result.bins(static_cast<Index>(si), 0));
            break;
        }

        // Noisy: drop the worst channel until none reaches the limit
        std::vector<std::string> chunkNoisy;
        for (int iteration = 1; iteration <= 100; ++iteration) {
            Info chunkInfo = info;
            for (const std::string& name : chunkNoisy) {
                chunkInfo.bads.push_back(name);
            }
            for (const std::string& name : allFlats) {
                chunkInfo.bads.push_back(name);
            }
            Expected<MaxwellFilter::Basis> basis = MaxwellFilter::computeBasis(chunkInfo, params.maxwell);
            if (!basis) {
                return std::unexpected(basis.error());
            }
            // The reconstruction of every channel from the full decomposition ("orig")
            MatrixXd good(basis->pS_decomp.cols(), length);
            for (Index k = 0, row = 0; k < nMeg; ++k) {
                if (basis->good_mask[static_cast<std::size_t>(k)]) {
                    good.row(row++) = chunk.row(megPicks[static_cast<std::size_t>(k)]);
                }
            }
            if (basis->cross_talk.size() > 0) {
                good = basis->cross_talk * good;
            }
            const MatrixXd recon = basis->S_decomp_full * (basis->pS_decomp * good);
            VectorXd range(static_cast<Index>(these.size()));
            for (std::size_t t = 0; t < these.size(); ++t) {
                const Eigen::RowVectorXd delta = chunk.row(megPicks[static_cast<std::size_t>(these[t])]) - recon.row(these[t]);
                range(static_cast<Index>(t)) = (delta.maxCoeff() - delta.minCoeff()) * basis->coil_scale(these[t]);
            }
            const double mean = range.mean();
            const double sd = std::sqrt((range.array() - mean).square().mean());
            const VectorXd z = (range.array() - mean) / sd;
            Index worst = 0;
            const double largest = z.maxCoeff(&worst);
            for (std::size_t t = 0; t < these.size(); ++t) {
                result.scores_noisy(these[t], static_cast<Index>(si)) = z(static_cast<Index>(t));
            }
            if (!(largest >= params.limit)) {
                break;
            }
            chunkNoisy.push_back(info.ch_names[static_cast<std::size_t>(megPicks[static_cast<std::size_t>(these[static_cast<std::size_t>(worst)])])]);
            these.erase(these.begin() + worst);
        }
        for (const std::string& name : chunkNoisy) {
            ++noisyCount[name];
        }
    }
    for (const int pick : megPicks) {
        const std::string& name = info.ch_names[static_cast<std::size_t>(pick)];
        if (noisyCount.contains(name) && noisyCount[name] >= minCount) {
            result.noisy.push_back(name);
        }
        if (flatCount.contains(name) && flatCount[name] >= minCount) {
            result.flat.push_back(name);
        }
    }
    Log::info("find_bad_channels_maxwell: {} noisy and {} flat of {} MEG channels", result.noisy.size(), result.flat.size(), nMeg);
    return result;
}
