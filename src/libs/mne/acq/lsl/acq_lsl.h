//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     acq_lsl.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Access header of mne_acq_lsl, the bridge between acquisition streams and the Lab Streaming Layer, in a single include.
 *
 * mne_acq_lsl registers the lsl:// scheme with the DeviceRegistry of mne_acq, so an LSL outlet on the network opens
 * as an acquisition device; the transport is the in-tree mne_lsl.
 */

#ifndef ACQ_LSL_ACQ_LSL_H
#define ACQ_LSL_ACQ_LSL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acq_lsl_global.h"
#include "lsl_backend.h"

#endif // ACQ_LSL_ACQ_LSL_H
