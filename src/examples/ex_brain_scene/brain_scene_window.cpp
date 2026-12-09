//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_scene_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The choice of the backend of an example window, the run loop with a frame limit, and the workbench of
 *           several clients.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_scene_window.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdio>
#include <optional>
#include <string_view>

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::unique_ptr<mne::viz::WorkbenchHost> make_window_host(const std::string& backend, const std::string& title, int width, int height)
{
    //! [window_host_usage]
    // One source file per backend makes its host; the example only names the backend
    mne::viz::WorkbenchHostOptions options;
    options.application = "MNE-CPP example";
    options.width = width;
    options.height = height;
    std::unique_ptr<mne::viz::WorkbenchHost> host;
    if (backend == "qt") {
        options.title = title + " (Qt)";
        host = make_qt_window_host(options);
    } else if (backend == "sdl") {
        options.title = title + " (SDL)";
        host = make_sdl_window_host(options);
    } else {
        std::fprintf(stderr, "Unknown backend '%s'; use qt or sdl\n", backend.c_str());
        return nullptr;
    }
    //! [window_host_usage]
    if (host && !host->is_open()) {
        std::fprintf(stderr, "No %s window: %s\n", backend.c_str(), host->error().c_str());
        return nullptr;
    }
    return host;
}


mne::viz::Dispatcher host_dispatcher(mne::viz::WorkbenchHost& host)
{
    return [&host](std::function<void()> task) {
        host.post(std::move(task));
    };
}


int run_window(mne::viz::WorkbenchHost& host, mne::viz::RenderSurfaceClient& client, int frames, const std::function<void(std::int64_t now_ms)>& tick)
{
    const std::int64_t first = host.frame_count();
    std::optional<std::int64_t> start;
    bool timedOut = false;
    const int drawn = host.run(client, [&](std::int64_t now) {
        if (tick) {
            tick(now);
        }
        if (frames < 0) {
            return;
        }
        // Close after the frames, or after five seconds where the platform draws none (offscreen)
        if (!start) {
            start = now;
        }
        if (host.frame_count() - first >= frames) {
            host.close();
        } else if (now - *start > 5000) {
            timedOut = true;
            host.close();
        }
    });
    return drawn > 0 || timedOut ? 0 : 1;
}


int show_surface(const std::string& backend, mne::viz::RenderSurfaceClient& client, const std::string& title, int frames)
{
    const std::unique_ptr<mne::viz::WorkbenchHost> host = make_window_host(backend, title);
    return host ? run_window(*host, client, frames) : 1;
}


void add_tiles(mne::viz::TileWorkspace& workspace, const std::vector<std::pair<std::string, mne::viz::RenderSurfaceClient*>>& tiles)
{
    //! [show_tiles_usage]
    // One workbench: the tiles side by side, split, tabbed or maximised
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
}


int show_tiles(const std::string& backend, const std::vector<std::pair<std::string, mne::viz::RenderSurfaceClient*>>& tiles, const std::string& title,
               int frames)
{
    mne::viz::TileWorkspace workspace;
    add_tiles(workspace, tiles);
    return show_surface(backend, workspace, title, frames);
}


const char* backend_option(int argc, char* argv[], const char* fallback)
{
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string_view(argv[i]) == "--backend") {
            return argv[i + 1];
        }
    }
    return fallback;
}


int show_brain_scene(const std::string& backend, mne::viz::BrainSceneView& view, int frames)
{
    return show_surface(backend, view, "MNE-CPP brain scene", frames);
}
