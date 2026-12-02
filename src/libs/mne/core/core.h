//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     core.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Access header of mne_core, the data model independent of file formats, in a single include.
 *
 * mne_core holds the measurement vocabulary (channel kinds, coil types, units, coordinate frames) and the data
 * structures that describe and carry a recording, as mne.Info, mne.io.Raw, mne.Epochs, mne.Evoked and
 * mne.Covariance do in MNE-Python. Reading and writing them is the job of the file formats built on it.
 */

#ifndef CORE_H
#define CORE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "annotation_event_utils.h"
#include "annotations.h"
#include "average_description.h"
#include "channel_info.h"
#include "channel_name.h"
#include "channel_position.h"
#include "compensation.h"
#include "constants.h"
#include "covariance.h"
#include "covariance_description.h"
#include "core_global.h"
#include "dig_point.h"
#include "dig_point_set.h"
#include "digitizer_data.h"
#include "epochs.h"
#include "events.h"
#include "evoked.h"
#include "evoked_set.h"
#include "info.h"
#include "info_base.h"
#include "info_id.h"
#include "named_matrix.h"
#include "projection.h"
#include "raw.h"
#include "transform.h"
#include "transform_set.h"

#endif // CORE_H
