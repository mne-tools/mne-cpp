//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_backend_sdl.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    `mne_scan --backend sdl`: the window in SDL3, with its drawn application menu (sdl::SDLHost).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_backends.h"

#include <mne/viz/backends/sdl/viz_sdl.h>

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::unique_ptr<mne::viz::WorkbenchHost> mne::make_scan_sdl_host(const viz::WorkbenchHostOptions& options)
{
    viz::sdl::SDLHost::Options sdl;
    sdl.title = options.title;
    sdl.width = options.width;
    sdl.height = options.height;
    return std::make_unique<viz::sdl::SDLHost>(std::move(sdl));
}
