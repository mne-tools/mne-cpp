//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_scene_window_sdl.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The SDL host of the example windows.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_scene_window.h"

#include <mne/viz/backends/sdl/viz_sdl.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::unique_ptr<mne::viz::WorkbenchHost> make_sdl_window_host(const mne::viz::WorkbenchHostOptions& options)
{
    //! [sdl_host_usage]
    mne::viz::sdl::SDLHost::Options sdlOptions;
    sdlOptions.title = options.title;
    sdlOptions.width = options.width;
    sdlOptions.height = options.height;
    return std::make_unique<mne::viz::sdl::SDLHost>(sdlOptions); // SDL GPU where a device exists, else the software renderer
    //! [sdl_host_usage]
}
