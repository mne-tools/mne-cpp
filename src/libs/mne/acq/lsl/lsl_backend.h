//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     lsl_backend.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    The lsl:// source: reads a Lab Streaming Layer stream.
 *
 * lsl://NAME opens the LSL stream called NAME (or the first stream matching type= or source_id=) as a device
 * with one input stream. It uses only the in-tree LSL implementation of acq/lsl, which speaks the LSL protocol
 * (discovery, data protocol 1.10, full info, time correction) with any LSL outlet, liblsl's included; liblsl
 * is not loaded. DeviceDescription::backendVersion is "in-tree".
 *
 * Samples keep the stream's format (float32, double64, int32, int16; int8 is widened to int16 and int64 is
 * read as double), and channel names, kinds and units come from the stream description (desc/channels/channel
 * with label, type and unit), falling back to the stream type and "TYPE n" names. The clock model maps
 * samples to LSL timestamps plus time_correction(), refreshed every second. Irregular-rate and string
 * (marker) streams are not supported yet.
 *
 * @code
 * mne::register_lsl_scheme(); // once, before the first lsl:// URI is opened
 * auto device = mne::AcquisitionDevice::open("lsl://BioSemi?timeout=5");
 * @endcode
 */

#ifndef ACQ_LSL_BACKEND_H
#define ACQ_LSL_BACKEND_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../acq_global.h"
#include "../stream_error.h"

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Registers the lsl:// scheme with DeviceRegistry::instance(). A program that opens lsl:// URIs calls this once
 * before; loading the library registers nothing, so a static link keeps only the backends a program registers.
 * Thread-safe; later calls return the first result.
 *
 * @return Success, or the error of the registration.
 */
ACQSHARED_EXPORT StreamError register_lsl_scheme();

} // namespace mne

#endif // ACQ_LSL_BACKEND_H
