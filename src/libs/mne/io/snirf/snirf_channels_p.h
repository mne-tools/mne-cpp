//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     snirf_channels_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Private: which channels write_raw_snirf() stores, for SNIRFWriter to check before it records.
 */

#ifndef IO_SNIRF_CHANNELS_P_H
#define IO_SNIRF_CHANNELS_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/error.h>
#include <mne/core/info.h>

//=============================================================================================================
// DEFINE NAMESPACE mne::detail
//=============================================================================================================

namespace mne::detail
{

/**
 * @param[in] info   The measurement info of fNIRS raw data.
 *
 * @return Nothing if write_raw_snirf() stores its channels (all continuous-wave amplitude, or all optical density, or
 *         HbO and HbR, named "S<source>_D<detector> <wavelength or type>"), else InvalidArgument.
 */
Expected<void> check_snirf_channels(const Info& info);

} // namespace mne::detail

#endif // IO_SNIRF_CHANNELS_P_H
