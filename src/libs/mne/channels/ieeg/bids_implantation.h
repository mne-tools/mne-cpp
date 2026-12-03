//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bids_implantation.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Reads an sEEG / ECoG implantation from a BIDS iEEG dataset.
 */

#ifndef CHANNELS_IEEG_BIDS_IMPLANTATION_H
#define CHANNELS_IEEG_BIDS_IMPLANTATION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "ieeg_implantation.h"

#include <mne/channels/channels_global.h>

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
 * Read a BIDS iEEG `*_electrodes.tsv` into an implantation.
 *
 * Units and the coordinate system come from the `*_coordsystem.json` in the same folder that
 * shares the longest name prefix; without one the file is refused, since the units are then
 * unknown. Contacts without coordinates are skipped. The `group` column assigns leads and
 * the `dimension` column ("[4x8]") the grid shape; a `type` naming depth, strip or grid sets
 * the lead type. Otherwise names and spacing decide, as in the IEEGImplantation constructor.
 *
 * @param[in]  electrodesTsv  Path to the *_electrodes.tsv file.
 * @param[out] error          Optional: why the file was refused.
 * @return The implantation; empty when the file was refused or has no placed contacts.
 *
 * @since 3.0.0
 */
CHANNELSSHARED_EXPORT IEEGImplantation read_implantation_bids(const std::string& electrodesTsv, std::string* error = nullptr);

} // namespace mne

#endif // CHANNELS_IEEG_BIDS_IMPLANTATION_H
