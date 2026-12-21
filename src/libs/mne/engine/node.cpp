//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     node.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Node definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "node.h"

#include <mne/core/info.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string_view mne::to_string(ResultKind kind) noexcept
{
    switch (kind) {
        case ResultKind::Evoked:
            return "evoked";
        case ResultKind::Covariance:
            return "covariance";
        case ResultKind::HeadPosition:
            return "head_position";
        case ResultKind::SourceEstimate:
            return "source_estimate";
        case ResultKind::Connectivity:
            return "connectivity";
        case ResultKind::Spectrum:
            return "spectrum";
        case ResultKind::ImageFrame:
            return "image_frame";
        case ResultKind::Other:
            return "other";
    }
    return "other";
}

//=============================================================================================================

std::string_view mne::to_string(PersonOutput output) noexcept
{
    switch (output) {
        case PersonOutput::None:
            return "None";
        case PersonOutput::Sensory:
            return "Sensory";
        case PersonOutput::Stimulation:
            return "Stimulation";
    }
    return "Unknown";
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Node::~Node() = default;

//=============================================================================================================

std::vector<NodeParameterInfo> Node::parameters() const
{
    return {};
}

//=============================================================================================================

EngineExpected<NodeParameterValue> Node::parameter(std::string_view id) const
{
    return engine_error(EngineErrorCode::InvalidParameter, std::format("the node has no parameter '{}'", id));
}

//=============================================================================================================

EngineExpected<std::unique_ptr<ParameterChange>> Node::stage_parameter(std::string_view id, const NodeParameterValue& /*value*/)
{
    return engine_error(EngineErrorCode::InvalidParameter, std::format("the node has no live parameter '{}'", id));
}

//=============================================================================================================

EngineExpected<std::shared_ptr<Node>> Node::replacement(std::string_view id, const NodeParameterValue& /*value*/) const
{
    return engine_error(EngineErrorCode::Failed, std::format("the node cannot be replaced to change '{}'", id));
}

//=============================================================================================================

std::vector<PublishedResultInfo> Node::published_results() const
{
    return {};
}

//=============================================================================================================

EngineExpected<JSONObject> Node::result_summary(std::string_view name) const
{
    return engine_error(EngineErrorCode::UnknownData, std::format("the node publishes no result '{}'", name));
}

//=============================================================================================================

EngineExpected<void> Node::observe(std::string_view data, const std::shared_ptr<Node>& /*publisher*/)
{
    return engine_error(EngineErrorCode::InvalidParameter, std::format("the node observes no '{}'", data));
}

//=============================================================================================================

void Node::set_outputs_read(const std::vector<bool>& /*read*/) noexcept
{
}

//=============================================================================================================

Eigen::Index Node::partition_units() const noexcept
{
    return 0;
}

//=============================================================================================================

BlockResult Node::process_partition(std::span<const BlockView> /*inputs*/, std::span<const BlockWriteView> /*outputs*/, Eigen::Index /*first*/,
                                    Eigen::Index /*end*/) noexcept MNE_NONBLOCKING
{
    return std::unexpected(EngineErrorCode::NotPrepared);
}

//=============================================================================================================

BlockResult SourceNode::acquire_samples(Eigen::Index /*samples*/, std::chrono::nanoseconds /*timeout*/) noexcept
{
    return std::unexpected(EngineErrorCode::Failed);
}

//=============================================================================================================

SourceClock SourceNode::clock() const noexcept
{
    return {};
}
