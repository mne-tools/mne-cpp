//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sdl_tray_p.h
 * @author   MNE-CPP Authors <info@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Image conversion and event delivery independent of a desktop tray; internal to mne_viz_sdl.
 */

#ifndef VIZ_SDL_SDL_TRAY_P_H
#define VIZ_SDL_SDL_TRAY_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/sdl/viz_sdl_global.h>
#include <mne/viz/figures/display_list.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>

struct SDL_Surface;

namespace mne::viz::sdl::detail
{

/** @return An owned RGBA copy of @p image, or nullptr for an empty or incomplete image. @since 3.0.0 */
VIZSDLSHARED_EXPORT SDL_Surface* tray_surface(const Image& image);

/**
 * @brief Delivers tray commands in order, even if the native menu is replaced between the click and the poll.
 * @since 3.0.0
 */
class VIZSDLSHARED_EXPORT TrayEvents
{
public:
    /** Registers a wake event after SDL video has started. @since 3.0.0 */
    TrayEvents();

    /** Queues @p id from a menu callback and wakes the event loop. @since 3.0.0 */
    void choose(const std::string& id);

    /** @return The next command, "quit" for an SDL quit event, or nothing after @p timeout. @since 3.0.0 */
    std::optional<std::string> wait(std::chrono::milliseconds timeout);

private:
    std::uint32_t m_wake;
    std::deque<std::string> m_chosen;
};

} // namespace mne::viz::sdl::detail

#endif // VIZ_SDL_SDL_TRAY_P_H
