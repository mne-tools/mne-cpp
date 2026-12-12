//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     acq_fiff.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Access header of mne_acq_fiff, the bridge between acquisition streams and FIFF, in a single include.
 *
 * mne_acq_fiff connects mne_acq to the file formats of mne_io: the fiff:// replay backend plays a FIFF recording as
 * an acquisition device, the FIFFRecorder writes a live stream to FIFF or BIDS, the stream info conversion maps
 * a StreamInfo to and from the measurement info of mne_core, and a HeadDigitization takes the points of a head with
 * a digitizer stylus (a PolhemusDigitizer or a SimulatedDigitizer) and writes them to FIFF or BIDS.
 */

#ifndef ACQ_FIFF_ACQ_FIFF_H
#define ACQ_FIFF_ACQ_FIFF_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acq_fiff_global.h"
#include "fiff_recorder.h"
#include "fiff_replay_backend.h"
#include "head_digitization.h"
#include "simulated_digitizer.h"
#include "stream_info_conversion.h"

#endif // ACQ_FIFF_ACQ_FIFF_H
