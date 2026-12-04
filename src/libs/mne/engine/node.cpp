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
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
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
