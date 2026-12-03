//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bids.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Access header of mne_bids, BIDS datasets, in a single include.
 *
 * mne_bids reads and writes datasets in the Brain Imaging Data Structure, as MNE-BIDS does: paths, dataset
 * descriptions, the channel, electrode, event and coordinate-system sidecars, iEEG implantations and raw data.
 */

#ifndef BIDS_BIDS_H
#define BIDS_BIDS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bids_channel.h"
#include "bids_const.h"
#include "bids_coordinate_system.h"
#include "bids_dataset_description.h"
#include "bids_electrode.h"
#include "bids_event.h"
#include "bids_global.h"
#include "bids_implantation.h"
#include "bids_path.h"
#include "bids_raw_data.h"
#include "bids_tsv_file.h"

#endif // BIDS_BIDS_H
