//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     channel_selection.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    A named group of channels, as the selections of mne.read_vectorview_selection.
 */

#ifndef CHANNELS_CHANNEL_SELECTION_H
#define CHANNELS_CHANNEL_SELECTION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "channels_global.h"
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief A named group of channels.
 *
 * @snippet ex_channels/main.cpp channel_selection_file_usage
 */
struct CHANNELSSHARED_EXPORT ChannelSelection
{
    std::string name;         /**< Group name, e.g. "Left-temporal". */
    mne::StringList channels; /**< Channel names, in file order. */

    bool operator==(const ChannelSelection&) const = default;
};

} // namespace mne

#endif // CHANNELS_CHANNEL_SELECTION_H
