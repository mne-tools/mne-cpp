//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2015-2026 MNE-CPP Authors
 *
 * @file     trigger_edge.cpp
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Limin Sun <limin.sun@childrens.harvard.edu>
 * @since    0.1.3
 * @date     July, 2015
 * @brief    DetectTrigger definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "trigger_edge.h"

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;

namespace
{

using ChannelSamples = Map<const RowVectorXd, 0, InnerStride<>>;

bool has_row(const MatrixXd& data, int channel)
{
    return channel >= 0 && channel < data.rows();
}

// One row of a column-major matrix, without a copy
ChannelSamples row_samples(const MatrixXd& data, int channel)
{
    return {data.data() + channel, data.cols(), InnerStride<>(data.outerStride())};
}

// Most flanks a row can hold: each one is followed by burstLength skipped samples
std::size_t most_flanks(Index samples, int burstLength)
{
    return static_cast<std::size_t>(burstLength >= 0 ? (samples + burstLength) / (static_cast<Index>(burstLength) + 1) : samples);
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::vector<MatrixXi> mne::to_event_matrix(const std::map<int, std::vector<TriggerEdge>>& triggers)
{
    std::vector<MatrixXi> events;
    events.reserve(triggers.size());
    for (const auto& [channel, flanks] : triggers) {
        MatrixXi& matrix = events.emplace_back(MatrixXi::Zero(std::ssize(flanks), 3));
        for (Index i = 0; i < matrix.rows(); ++i) {
            matrix(i, 0) = flanks[static_cast<std::size_t>(i)].sample;
            matrix(i, 2) = static_cast<int>(flanks[static_cast<std::size_t>(i)].value);
        }
    }
    return events;
}

//=============================================================================================================

std::size_t mne::find_trigger_flanks_max(const ChannelSamples& samples,
                                         int offset,
                                         double threshold,
                                         bool removeOffset,
                                         int burstLength,
                                         std::span<TriggerEdge> flanks) noexcept MNE_NONBLOCKING
{
    std::size_t found = 0;
    const double reference = removeOffset && samples.size() > 0 ? samples(0) : 0.0;
    for (Index j = 0; j < samples.size() && found < flanks.size(); ++j) {
        const double value = removeOffset ? samples(j) - reference : samples(j);
        if (value >= threshold) {
            flanks[found++] = {offset + static_cast<int>(j), samples(j)};
            j += burstLength;
        }
    }
    return found;
}

//=============================================================================================================

std::vector<mne::TriggerEdge> mne::detect_trigger_flanks_max(const MatrixXd& data,
                                                             int channel,
                                                             int offset,
                                                             double threshold,
                                                             bool removeOffset,
                                                             int burstLength)
{
    if (!has_row(data, channel) || data.cols() == 0) {
        return {};
    }
    std::vector<TriggerEdge> flanks(most_flanks(data.cols(), burstLength));
    flanks.resize(find_trigger_flanks_max(row_samples(data, channel), offset, threshold, removeOffset, burstLength, flanks));
    return flanks;
}

//=============================================================================================================

std::map<int, std::vector<mne::TriggerEdge>> mne::detect_trigger_flanks_max(const MatrixXd& data,
                                                                            std::span<const int> channels,
                                                                            int offset,
                                                                            double threshold,
                                                                            bool removeOffset,
                                                                            int burstLength)
{
    std::map<int, std::vector<TriggerEdge>> triggers;
    for (const int channel : channels) {
        triggers[channel] = detect_trigger_flanks_max(data, channel, offset, threshold, removeOffset, burstLength);
    }
    return triggers;
}

//=============================================================================================================

std::size_t mne::find_trigger_flanks_grad(const ChannelSamples& samples,
                                          int offset,
                                          double threshold,
                                          TriggerEdgeDirection direction,
                                          int burstLength,
                                          std::span<TriggerEdge> flanks) noexcept MNE_NONBLOCKING
{
    std::size_t found = 0;
    for (Index j = 0; j < samples.size() && found < flanks.size(); ++j) {
        const double change = j > 0 ? samples(j) - samples(j - 1) : 0.0;
        const double value = direction == TriggerEdgeDirection::Falling ? -change : change;
        if (value >= threshold) {
            flanks[found++] = {offset + static_cast<int>(j), value};
            j += burstLength;
        }
    }
    return found;
}

//=============================================================================================================

std::vector<mne::TriggerEdge> mne::detect_trigger_flanks_grad(const MatrixXd& data,
                                                              int channel,
                                                              int offset,
                                                              double threshold,
                                                              TriggerEdgeDirection direction,
                                                              int burstLength)
{
    if (!has_row(data, channel)) {
        return {};
    }
    std::vector<TriggerEdge> flanks(most_flanks(data.cols(), burstLength));
    flanks.resize(find_trigger_flanks_grad(row_samples(data, channel), offset, threshold, direction, burstLength, flanks));
    return flanks;
}

//=============================================================================================================

std::map<int, std::vector<mne::TriggerEdge>> mne::detect_trigger_flanks_grad(const MatrixXd& data,
                                                                             std::span<const int> channels,
                                                                             int offset,
                                                                             double threshold,
                                                                             TriggerEdgeDirection direction,
                                                                             int burstLength)
{
    std::map<int, std::vector<TriggerEdge>> triggers;
    for (const int channel : channels) {
        triggers[channel] = detect_trigger_flanks_grad(data, channel, offset, threshold, direction, burstLength);
    }
    return triggers;
}
