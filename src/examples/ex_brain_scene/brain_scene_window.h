//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_scene_window.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The windows of the examples: a viz::WorkbenchHost of the backend chosen at run time (--backend qt|sdl),
 *           made by one source file per backend, or one that reports the backend as not built, so an example shows
 *           a brain scene, figures or panels without #ifdef and without toolkit code of its own.
 */

#ifndef EX_BRAIN_SCENE_WINDOW_H
#define EX_BRAIN_SCENE_WINDOW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

/**
 * Makes the Qt host of an example window (qt::QtWorkbenchHost, which makes the QApplication).
 *
 * @param[in] options   Title and size of the window.
 *
 * @return The host; nullptr if the example was built without mne_viz_qt.
 */
std::unique_ptr<mne::viz::WorkbenchHost> make_qt_window_host(const mne::viz::WorkbenchHostOptions& options);

/**
 * Makes the SDL host of an example window (sdl::SDLHost: SDL GPU, or the software renderer without a GPU).
 *
 * @param[in] options   Title and size of the window.
 *
 * @return The host, whose is_open() says whether its window opened; nullptr if the example was built without
 *         mne_viz_sdl.
 */
std::unique_ptr<mne::viz::WorkbenchHost> make_sdl_window_host(const mne::viz::WorkbenchHostOptions& options);

/**
 * Makes the host of an example window in a backend; the window shows nothing before run_window().
 *
 * @param[in] backend  "qt" or "sdl".
 * @param[in] title    Window title; the backend's name is appended.
 * @param[in] width    Width in logical units.
 * @param[in] height   Height in logical units.
 *
 * @return The host; nullptr, with the reason printed, for an unknown backend, one that was not built or a window
 *         that could not be opened.
 */
std::unique_ptr<mne::viz::WorkbenchHost> make_window_host(const std::string& backend, const std::string& title, int width = 960, int height = 640);

/**
 * @param[in] host   The host of the window; it outlives the views that use the dispatcher.
 *
 * @return A dispatcher that runs the tasks of a view's worker threads on the host's thread, e.g. for a
 *         BrainSceneView.
 */
mne::viz::Dispatcher host_dispatcher(mne::viz::WorkbenchHost& host);

/**
 * Shows a render surface client in the host's window until the window closes or the frames are drawn.
 *
 * @param[in] host     The host.
 * @param[in] client   The client, e.g. a BrainSceneView, FigureView, PanelView or TileWorkspace.
 * @param[in] frames   Frames to draw before closing, or five seconds where the platform draws none (offscreen);
 *                     -1 to run until the window closes.
 * @param[in] tick     Called about every 16 ms with the host's clock in milliseconds, e.g. to poll a source; may be
 *                     empty.
 *
 * @return The exit code: 0 if frames were drawn or the time ran out.
 */
int run_window(mne::viz::WorkbenchHost& host, mne::viz::RenderSurfaceClient& client, int frames = -1,
               const std::function<void(std::int64_t now_ms)>& tick = {});

/**
 * Shows a render surface client in the window of a backend.
 *
 * @param[in] backend  "qt" or "sdl".
 * @param[in] client   The client.
 * @param[in] title    Window title.
 * @param[in] frames   Frames to draw before closing; -1 to run until the window closes.
 *
 * @return The exit code; failure for an unknown backend or one that was not built.
 */
int show_surface(const std::string& backend, mne::viz::RenderSurfaceClient& client, const std::string& title, int frames = -1);

/**
 * Lays several render surface clients side by side, as the tiles of one workbench (viz::TileWorkspace).
 *
 * @param[in] workspace  The workspace the tiles are added to.
 * @param[in] tiles      Title and client of each tile, from left to right.
 */
void add_tiles(mne::viz::TileWorkspace& workspace, const std::vector<std::pair<std::string, mne::viz::RenderSurfaceClient*>>& tiles);

/**
 * Shows several render surface clients side by side, as the tiles of one workbench, in the window of a backend.
 *
 * @param[in] backend  "qt" or "sdl".
 * @param[in] tiles    Title and client of each tile, from left to right.
 * @param[in] title    Window title.
 * @param[in] frames   Frames to draw before closing; -1 to run until the window closes.
 *
 * @return The exit code; failure for an unknown backend or one that was not built.
 */
int show_tiles(const std::string& backend, const std::vector<std::pair<std::string, mne::viz::RenderSurfaceClient*>>& tiles, const std::string& title,
               int frames = -1);

/**
 * Reads the backend of the example window from the command line.
 *
 * @param[in] argc       Number of arguments.
 * @param[in] argv       The arguments; "--backend qt" or "--backend sdl" chooses the backend.
 * @param[in] fallback   The backend without the option.
 *
 * @return The chosen backend.
 */
const char* backend_option(int argc, char* argv[], const char* fallback = "qt");

/**
 * Shows a brain scene in the window of a backend.
 *
 * @param[in] backend  "qt" or "sdl".
 * @param[in] view     The view; made with the immediate dispatcher, as it loads nothing in the background.
 * @param[in] frames   Frames to draw before closing; -1 to run until the window closes.
 *
 * @return The exit code; failure for an unknown backend or one that was not built.
 */
int show_brain_scene(const std::string& backend, mne::viz::BrainSceneView& view, int frames = -1);

#endif // EX_BRAIN_SCENE_WINDOW_H
