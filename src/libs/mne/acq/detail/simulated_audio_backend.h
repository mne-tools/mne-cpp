//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     simulated_audio_backend.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Registration of simulated-audio://, a clocked audio output device simulated in software.
 */

#ifndef ACQ_SIMULATED_AUDIO_BACKEND_H
#define ACQ_SIMULATED_AUDIO_BACKEND_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/device_registry.h>

//=============================================================================================================
// DEFINE NAMESPACE mne::detail
//=============================================================================================================

namespace mne::detail
{

/** Registers simulated-audio:// with @p registry. */
StreamError register_simulated_audio_scheme(DeviceRegistry& registry);

} // namespace mne::detail

#endif // ACQ_SIMULATED_AUDIO_BACKEND_H
