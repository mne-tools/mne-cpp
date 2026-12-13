//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sdl_tray.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    make_tray_icon() of mne_viz_sdl: a viz::TrayIcon with SDL_CreateTray (SDL 3.2 and newer).
 */

#ifndef VIZ_SDL_SDL_TRAY_H
#define VIZ_SDL_SDL_TRAY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/sdl/viz_sdl_global.h>

#include <mne/viz/workbench/tray_icon.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz::sdl
//=============================================================================================================

namespace mne::viz::sdl
{

//=============================================================================================================
/**
 * Makes an icon in the notification area or the menu bar with SDL3's trays; SDL's video subsystem is started for it
 * (on macOS as a background application, without a Dock icon, unless a window started it already) and stopped with
 * it. On macOS a monochrome icon becomes a template image, which the menu bar tints for light and dark (SDL itself
 * shows the image as it is). A program with a window polls with wait(0); its event loop delivers the clicks.
 *
 * @param[in] options   The icon, its tooltip and menu.
 *
 * @return The icon; nullptr where SDL has no tray (a desktop without one, SDL's dummy and offscreen video drivers).
 *
 * @since 3.0.0
 */
VIZSDLSHARED_EXPORT std::unique_ptr<viz::TrayIcon> make_tray_icon(const viz::TrayIconOptions& options);

} // namespace mne::viz::sdl

#endif // VIZ_SDL_SDL_TRAY_H
