//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_scene_window_sdl.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    A brain scene of the examples in an SDL window, and the choice of the backend.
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
#include <string_view>

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

int show_brain_scene_sdl(mne::viz::BrainSceneView& view, int frames)
{
    //! [brain_scene_view_sdl_usage]
    mne::viz::sdl::SDLHost::Options options;
    options.title = "MNE-CPP brain scene (SDL)";
    options.width = 960;
    options.height = 640;
    options.frame_limit = frames;
    mne::viz::sdl::SDLHost host(options); // SDL GPU where a device exists, else the software renderer
    if (!host.is_open()) {
        std::fprintf(stderr, "No SDL window: %s\n", host.error().c_str());
        return 1;
    }
    const int drawn = host.run(view); // the frames drawn
    //! [brain_scene_view_sdl_usage]
    return drawn > 0 ? 0 : 1;
}
