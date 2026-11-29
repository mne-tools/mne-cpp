//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     channel_position.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     October 2012
 * @brief    Implementation of @ref ChannelPosition: streaming of the coil-frame origin and (ex, ey, ez) orientation triad sub-record.
 *
 * Twelve floats on disk (r0, ex, ey, ez), matching the legacy
 * @c fiffChPosRec struct so the record can be streamed without per-field
 * marshalling.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "channel_position.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ChannelPosition::ChannelPosition()
: coil_type(0)
, r0(Eigen::Vector3f::Zero())
, ex(Eigen::Vector3f::Zero())
, ey(Eigen::Vector3f::Zero())
, ez(Eigen::Vector3f::Zero())
{
}

//=============================================================================================================

ChannelPosition::ChannelPosition(const ChannelPosition& p_ChannelPosition)
: coil_type(p_ChannelPosition.coil_type)
{
    for (std::int32_t i = 0; i < 3; ++i) {
        r0[i] = p_ChannelPosition.r0[i];
        ex[i] = p_ChannelPosition.ex[i];
        ey[i] = p_ChannelPosition.ey[i];
        ez[i] = p_ChannelPosition.ez[i];
    }
}

//=============================================================================================================

ChannelPosition::~ChannelPosition()
{
}
