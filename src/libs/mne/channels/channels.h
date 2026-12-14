//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     channels.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Access header of mne_channels, layouts, montages and channel selections, in a single include.
 *
 * mne_channels describes where channels are and which belong together, as mne.channels does: sensor layouts and
 * their files, montages (DigMontage), channel selections and derivations; channels/ieeg covers sEEG and ECoG
 * implantations, their surface maps and reading them from BIDS iEEG electrodes (read_implantation_bids()).
 */

#ifndef CHANNELS_CHANNELS_H
#define CHANNELS_CHANNELS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "asa_electrode_reader.h"
#include "channel_derivation.h"
#include "channel_selection.h"
#include "channel_selection_file.h"
#include "channels_global.h"
#include "dig_montage.h"
#include "layout.h"
#include "layout_maker.h"
#include "layout_port.h"
#include "meg_canonical_info.h"

#include "ieeg/bids_implantation.h"
#include "ieeg/ieeg_implantation.h"
#include "ieeg/ieeg_surface_map.h"

#endif // CHANNELS_CHANNELS_H
