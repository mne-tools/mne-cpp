//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     meg_canonical_info.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Canonical MEG sensor sets of the Neuromag and CTF systems, as mne.channels.read_meg_canonical_info.
 *
 * The sensor positions and orientations of a Vectorview / TRIUX (306 channels), a CTF 151 and a CTF 275 helmet in
 * device coordinates, from the tables MNE-Python 1.12 added (mne/channels/data/canonical_meg, BSD-3-Clause) to map
 * the field of one MEG system onto another.
 */

#ifndef CHANNELS_MEG_CANONICAL_INFO_H
#define CHANNELS_MEG_CANONICAL_INFO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "channels_global.h"

#include <mne/base/error.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string_view>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class Info;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * The canonical MEG sensors of a system as mne.channels.read_meg_canonical_info(system): one MEG channel per sensor
 * with its coil type, position and orientation (ex, ey, ez) in device coordinates, unit T/m for the Neuromag planar
 * gradiometers and T for the magnetometers and the CTF axial gradiometers, a sampling frequency of 1000 Hz and the
 * identity as device to head transform.
 *
 * @param[in] system   "neuromag" (306 channels), "ctf151" or "ctf275".
 *
 * @return The measurement info of the sensors, or why there is none (an unknown system).
 *
 * @since 3.0.0
 */
[[nodiscard]] CHANNELSSHARED_EXPORT Expected<Info> read_meg_canonical_info(std::string_view system);

} // namespace mne

#endif // CHANNELS_MEG_CANONICAL_INFO_H
