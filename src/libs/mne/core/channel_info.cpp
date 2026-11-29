//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     channel_info.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Limin Sun <liminsun@nmr.mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Andreas Griesshammer <ag@fieldlineinc.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     October 2012
 * @brief    Implementation of @ref ChannelInfo: read / write of the FIFF_CH_INFO record and the conversion helpers used by the channel-picking path.
 *
 * Field layout matches the on-disk @c fiffChInfoRec; the helpers here
 * preserve parity with the @c ch_info dicts produced by
 * @c mne.io.meas_info in MNE-Python.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "channel_info.h"

#include "constants.h"
#include <mne/base/log.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ChannelInfo::ChannelInfo()
: scanNo(0)
, logNo(0)
, kind(0)
, range(1.0f)
, cal(1.0f)
, unit(0)
, unit_mul(0)
, ch_name()
, coil_trans()
, eeg_loc()
, coord_frame(FIFFV_COORD_UNKNOWN)
{
    coil_trans.setIdentity();
    eeg_loc.setZero();
}

//=============================================================================================================

ChannelInfo::ChannelInfo(const ChannelInfo& p_ChannelInfo)
: scanNo(p_ChannelInfo.scanNo)
, logNo(p_ChannelInfo.logNo)
, kind(p_ChannelInfo.kind)
, range(p_ChannelInfo.range)
, cal(p_ChannelInfo.cal)
, chpos(p_ChannelInfo.chpos)
, unit(p_ChannelInfo.unit)
, unit_mul(p_ChannelInfo.unit_mul)
, ch_name(p_ChannelInfo.ch_name)
, coil_trans(p_ChannelInfo.coil_trans)
, eeg_loc(p_ChannelInfo.eeg_loc)
, coord_frame(p_ChannelInfo.coord_frame)
{
}

//=============================================================================================================

ChannelInfo::~ChannelInfo()
{
}

//=============================================================================================================

bool ChannelInfo::checkEegLocations(const std::vector<ChannelInfo>& chs, int nch)
{
    const float close = 0.02f;
    for (int k = 0; k < nch; k++) {
        if (chs.at(k).kind == FIFFV_EEG_CH) {
            if (chs.at(k).chpos.r0.norm() < close) {
                mne::Log::critical("Some EEG channels do not have locations assigned.");
                return false;
            }
        }
    }
    return true;
}

//=============================================================================================================

bool ChannelInfo::isValidEeg() const
{
    constexpr float TOO_CLOSE = 1e-4f;
    return kind == FIFFV_EEG_CH && chpos.r0.norm() >= TOO_CLOSE && chpos.coil_type != FIFFV_COIL_NONE;
}
