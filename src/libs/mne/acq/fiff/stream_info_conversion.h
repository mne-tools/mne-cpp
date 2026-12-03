//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     stream_info_conversion.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Lossless conversion between StreamInfo and mne::Info.
 *
 * Part of the separate bridge library mne_acq_fiff, the only mne_acq component that depends on FIFF
 * (and therefore Qt); mne_acq itself stays standard-library only.
 *
 * Round trip: per-channel fields map to StreamChannelInfo (name, kind, unit, scale = cal * range) and
 * are kept verbatim in StreamChannelInfo::fiff; everything else of Info is stored serialized in an
 * StreamExtension with schema "fiff.MeasInfo/1". to_info(from_info(x)) equals x field by field.
 * When a channel was edited in StreamInfo, the edited per-channel fields win.
 */

#ifndef ACQ_STREAM_INFO_CONVERSION_H
#define ACQ_STREAM_INFO_CONVERSION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acq_fiff_global.h"
#include "../stream_error.h"
#include "../sample_format.h"
#include "../stream_info.h"

#include <mne/core/info.h>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Describes a FIFF measurement as a stream.
 *
 * @param[in] info     FIFF measurement info.
 * @param[in] format   Native format the producer will store (FIFF replay: the file's data type).
 *
 * @return The stream description, version 0.
 */
ACQIOSHARED_EXPORT StreamInfo from_info(const mne::Info& info,
                                        SampleFormat format = SampleFormat::Float32);

//=============================================================================================================
/**
 * Builds FIFF measurement info for a stream, e.g. for recording any source to FIFF.
 *
 * @param[in] info   Stream description. Channels without StreamChannelInfo::fiff get FIFF fields derived
 *                   from kind and unit; a StreamUnit::Unknown channel becomes FIFFV_MISC_CH with
 *                   FIFF_UNIT_NONE rather than a guessed unit.
 *
 * @return The FIFF info, or UnsupportedFormat for complex or segmented streams (no FIFF representation),
 *         InvalidParameter for a corrupt fiff.MeasInfo/1 extension.
 */
ACQIOSHARED_EXPORT StreamExpected<mne::Info> to_info(const StreamInfo& info);

} // namespace mne

#endif // ACQ_STREAM_INFO_CONVERSION_H
