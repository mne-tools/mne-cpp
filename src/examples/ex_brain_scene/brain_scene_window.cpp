//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_scene_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The choice of the window that shows a brain scene.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_scene_window.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdio>
#include <string_view>

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

int show_brain_scene(const char* backend, mne::viz::BrainSceneView& view, int frames)
{
    const std::string_view name = backend ? backend : "";
    if (name == "qt") {
        return show_brain_scene_qt(view, frames);
    }
    if (name == "sdl") {
        return show_brain_scene_sdl(view, frames);
    }
    std::fprintf(stderr, "Unknown backend '%s'; use qt or sdl\n", backend ? backend : "");
    return 1;
}
