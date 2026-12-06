//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    mne_scan_sdl: the window of MNE Scan 3.0 in an SDL3 host, with a drawn application menu.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/viz/backends/sdl/viz_sdl.h>
#include <mne/viz/viz.h>
#include <scan_window.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdio>
#include <format>
#include <map>
#include <string>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    ScanWindowArguments arguments = parse_scan_window_arguments(argc, argv, "sdl");
    if (arguments.help || !arguments.error.empty()) {
        if (!arguments.error.empty()) {
            std::fputs(std::format("mne_scan_sdl: {}\n", arguments.error).c_str(), stderr);
        }
        std::fputs(scan_window_usage("mne_scan_sdl").c_str(), arguments.help ? stdout : stderr);
        return arguments.help ? 0 : 2;
    }
    if (arguments.options.service.executable.empty()) {
#if defined(_WIN32)
        arguments.options.service.executable = executable_dir() / "mne_scan.exe";
#else
        arguments.options.service.executable = executable_dir() / "mne_scan";
#endif
    }

    sdl::SDLHost::Options hostOptions;
    hostOptions.title = "MNE Scan";
    hostOptions.width = arguments.width;
    hostOptions.height = arguments.height;
    hostOptions.frame_limit = arguments.frames;
    sdl::SDLHost host(hostOptions);
    if (!host.is_open()) {
        std::fputs(std::format("mne_scan_sdl: no window: {}\n", host.error()).c_str(), stderr);
        return 1;
    }

    ScanWindow window(arguments.options);
    TileWorkspace& workspace = window.workspace();
    const FontTextMetrics metrics(hostOptions.fonts);

    // Detached tiles get windows of their own; closing one docks the tile again
    std::map<std::string, int> windows;
    TileWorkspace::Callbacks callbacks = workspace.callbacks();
    callbacks.detach_requested = [&](const std::string& tile) {
        if (RenderSurfaceClient* view = workspace.detached_view(tile)) {
            view->set_text_metrics(&metrics);
            windows[tile] = host.open_window(*view, "MNE Scan \xE2\x80\x94 " + workspace.tile(tile)->title, 900, 600);
        }
    };
    callbacks.redock_requested = [&](const std::string& tile) {
        if (const auto it = windows.find(tile); it != windows.end()) {
            host.close_window(it->second);
            windows.erase(it);
        }
        workspace.redock(tile);
    };
    workspace.set_callbacks(callbacks);
    host.set_window_closed_handler([&](int id) {
        for (auto it = windows.begin(); it != windows.end(); ++it) {
            if (it->second == id) {
                const std::string tile = it->first;
                windows.erase(it);
                workspace.redock(tile);
                return;
            }
        }
    });

    bool close = false;
    ScanWindow::HostHooks hooks;
    hooks.close = [&]() {
        close = true;
        host.close();
    };
    window.set_host(hooks);
    window.start();

    // Closing the window while the service records asks first: the loop runs on until the operator decided
    int frames = 0;
    ScanFrameStatistics statistics;
    for (;;) {
        frames += host.run(window.root(), [&](std::int64_t now) {
            window.update(now);
            if (arguments.stats) {
                // Every frame is drawn, also unchanged ones; the time of the last one goes by what it showed
                if (host.last_frame_ms() > 0.0) {
                    statistics.add(host.last_frame_ms(), window);
                }
                if (RenderSurface* surface = window.root().surface()) {
                    surface->request_update();
                }
            }
        });
        if (close || (arguments.frames >= 0 && frames >= arguments.frames) || window.request_close()) {
            break;
        }
    }
    if (arguments.stats) {
        std::fputs(statistics.summary(std::format("SDL host, {}", host.renderer_name())).c_str(), stdout);
    }
    return 0;
}
