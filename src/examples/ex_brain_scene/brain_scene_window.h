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
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne::viz
{
class BrainSceneView;
} // namespace mne::viz

//=============================================================================================================
/**
 * Shows the view in a Qt window (a RenderSurfaceView drawing with QRhi), in the running QApplication or one of
 * its own.
 *
 * @param[in] view     The view.
 * @param[in] frames   Frames to draw before closing; -1 to run until the window closes.
 *
 * @return The exit code; failure if the example was built without mne_viz_qt.
 */
int show_brain_scene_qt(mne::viz::BrainSceneView& view, int frames);

//=============================================================================================================
/**
 * Shows the view in an SDL window (SDL GPU, or the software renderer without a GPU).
 *
 * @param[in] view     The view.
 * @param[in] frames   Frames to draw before closing; -1 to run until the window closes.
 *
 * @return The exit code; failure if the example was built without mne_viz_sdl.
 */
int show_brain_scene_sdl(mne::viz::BrainSceneView& view, int frames);

//=============================================================================================================
/**
 * Shows the view in the window of a backend.
 *
 * @param[in] backend  "qt" or "sdl".
 * @param[in] view     The view.
 * @param[in] frames   Frames to draw before closing; -1 to run until the window closes.
 *
 * @return The exit code; failure for an unknown backend or one that was not built.
 */
int show_brain_scene(const char* backend, mne::viz::BrainSceneView& view, int frames = -1);

#endif // EX_BRAIN_SCENE_WINDOW_H
