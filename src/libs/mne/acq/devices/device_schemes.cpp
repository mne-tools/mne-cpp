//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     device_schemes.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Registration of all device schemes.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "device_schemes.h"

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

mne::StreamError mne::register_device_schemes()
{
    for (StreamError (*registration)() : {&register_brainamp_scheme, &register_tmsi_scheme, &register_gusbamp_scheme, &register_eego_scheme,
                                          &register_neuromag_scheme, &register_polhemus_scheme, &register_ftbuffer_scheme,
                                          &register_rtserver_scheme, &register_natus_scheme, &register_babymeg_scheme,
                                          &register_brainflow_scheme, &register_streaming_board_scheme,
                                          &register_brainflow_file_scheme, &register_simulated_audio_scheme, &register_blochsim_scheme}) {
        if (StreamError error = registration(); !error.ok()) {
            return error;
        }
    }
    return {};
}
