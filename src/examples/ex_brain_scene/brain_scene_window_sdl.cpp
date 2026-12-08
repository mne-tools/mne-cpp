//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_scene_window_sdl.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    A brain scene or another render surface client of the examples in an SDL window.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_scene_window.h"

#include <mne/viz/backends/sdl/viz_sdl.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdio>
#include <string>
#include <string_view>

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

int show_surface_sdl(mne::viz::RenderSurfaceClient& client, const char* title, int frames)
{
    //! [sdl_host_usage]
    mne::viz::sdl::SDLHost::Options options;
    options.title = std::string(title) + " (SDL)";
    options.width = 960;
    options.height = 640;
    options.frame_limit = frames;
    mne::viz::sdl::SDLHost host(options); // SDL GPU where a device exists, else the software renderer
    if (!host.is_open()) {
        std::fprintf(stderr, "No SDL window: %s\n", host.error().c_str());
        return 1;
    }
    const int drawn = host.run(client); // the frames drawn
    //! [sdl_host_usage]
    return drawn > 0 ? 0 : 1;
}
