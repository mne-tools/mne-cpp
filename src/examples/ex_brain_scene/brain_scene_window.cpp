//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_scene_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The choice of the window that shows a brain scene or other render surface clients, and the workbench of
 *           several clients.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_scene_window.h"

#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdio>
#include <string_view>

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

int show_surface(const char* backend, mne::viz::RenderSurfaceClient& client, const char* title, int frames)
{
    const std::string_view name = backend ? backend : "";
    if (name == "qt") {
        return show_surface_qt(client, title, frames);
    }
    if (name == "sdl") {
        return show_surface_sdl(client, title, frames);
    }
    std::fprintf(stderr, "Unknown backend '%s'; use qt or sdl\n", backend ? backend : "");
    return 1;
}

//=============================================================================================================

int show_tiles(const char* backend, const std::vector<std::pair<std::string, mne::viz::RenderSurfaceClient*>>& tiles, const char* title,
               int frames)
{
    //! [show_tiles_usage]
    mne::viz::TileWorkspace workspace; // one workbench: the tiles side by side, split, tabbed or maximised
    std::string previous;
    for (std::size_t i = 0; i < tiles.size(); ++i) {
        mne::viz::WorkbenchTile tile;
        tile.id = "tile" + std::to_string(i);
        tile.title = tiles[i].first;
        tile.client = tiles[i].second;
        tile.closable = false;
        workspace.add_tile(tile, previous, previous.empty() ? mne::viz::DockSide::Center : mne::viz::DockSide::Right);
        previous = tile.id;
    }
    //! [show_tiles_usage]
    return show_surface(backend, workspace, title, frames);
}

//=============================================================================================================

const char* backend_option(int argc, char* argv[], const char* fallback)
{
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string_view(argv[i]) == "--backend") {
            return argv[i + 1];
        }
    }
    return fallback;
}

//=============================================================================================================

int show_brain_scene(const char* backend, mne::viz::BrainSceneView& view, int frames)
{
    return show_surface(backend, view, "MNE-CPP brain scene", frames);
}
