//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_scene_window.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The windows that show a brain scene in the examples: one source file per backend, or one that reports
 *           the backend as not built, so an example chooses its backend at run time without #ifdef.
 */

#ifndef EX_BRAIN_SCENE_WINDOW_H
#define EX_BRAIN_SCENE_WINDOW_H

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne::viz
{
class BrainSceneView;
class RenderSurfaceClient;
} // namespace mne::viz

//=============================================================================================================
/**
 * Shows a render surface client in a Qt window (a RenderSurfaceView drawing with QRhi), in the running
 * QApplication or one of its own.
 *
 * @param[in] client   The client, e.g. a BrainSceneView, FigureView or PanelView.
 * @param[in] title    Window title.
 * @param[in] frames   Frames to draw before closing; -1 to run until the window closes.
 *
 * @return The exit code; failure if the example was built without mne_viz_qt.
 */
int show_surface_qt(mne::viz::RenderSurfaceClient& client, const char* title, int frames);

//=============================================================================================================
/**
 * Shows a render surface client in an SDL window (SDL GPU, or the software renderer without a GPU).
 *
 * @param[in] client   The client.
 * @param[in] title    Window title.
 * @param[in] frames   Frames to draw before closing; -1 to run until the window closes.
 *
 * @return The exit code; failure if the example was built without mne_viz_sdl.
 */
int show_surface_sdl(mne::viz::RenderSurfaceClient& client, const char* title, int frames);

//=============================================================================================================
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
int show_surface(const char* backend, mne::viz::RenderSurfaceClient& client, const char* title, int frames = -1);

//=============================================================================================================
/**
 * Shows several render surface clients side by side, as the tiles of one workbench (viz::TileWorkspace), in the
 * window of a backend.
 *
 * @param[in] backend  "qt" or "sdl".
 * @param[in] tiles    Title and client of each tile, from left to right.
 * @param[in] title    Window title.
 * @param[in] frames   Frames to draw before closing; -1 to run until the window closes.
 *
 * @return The exit code; failure for an unknown backend or one that was not built.
 */
int show_tiles(const char* backend, const std::vector<std::pair<std::string, mne::viz::RenderSurfaceClient*>>& tiles, const char* title,
               int frames = -1);

//=============================================================================================================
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

//=============================================================================================================
/**
 * Shows a brain scene in the window of a backend.
 *
 * @param[in] backend  "qt" or "sdl".
 * @param[in] view     The view.
 * @param[in] frames   Frames to draw before closing; -1 to run until the window closes.
 *
 * @return The exit code; failure for an unknown backend or one that was not built.
 */
int show_brain_scene(const char* backend, mne::viz::BrainSceneView& view, int frames = -1);

#endif // EX_BRAIN_SCENE_WINDOW_H
