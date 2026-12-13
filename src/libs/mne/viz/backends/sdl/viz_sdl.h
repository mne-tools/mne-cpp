//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     viz_sdl.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Access header of mne_viz_sdl, the SDL backend of mne_viz, in a single include.
 *
 * mne_viz_sdl hosts the views of mne_viz in an SDL window; SDL itself stays out of the public headers.
 */

#ifndef VIZ_SDL_VIZ_SDL_H
#define VIZ_SDL_VIZ_SDL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "viz_sdl_global.h"

#include "host/sdl_host.h"

#include "renderer/sdl_offscreen_renderer.h"

#include "services/sdl_tray.h"

#endif // VIZ_SDL_VIZ_SDL_H
