//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_scene_window_sdl_unavailable.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The SDL window of the example where mne_viz_sdl is not built.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_scene_window.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdio>

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

int show_surface_sdl(mne::viz::RenderSurfaceClient& /*client*/, const char* /*title*/, int /*frames*/)
{
    std::fputs("the example window was built without mne_viz_sdl\n", stderr);
    return 1;
}
