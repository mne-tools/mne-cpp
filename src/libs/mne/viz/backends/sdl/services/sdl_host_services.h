//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sdl_host_services.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The host services of mne_viz_sdl with SDL3: pointer shapes, clipboard and text input (input methods);
 *           internal to mne_viz_sdl.
 *
 * SDLHost offers them to its clients as a viz::RenderSurface; the native file dialogs are run by SDLHost, whose
 * event loop hands their answers over.
 */

#ifndef VIZ_SDL_SDL_HOST_SERVICES_H
#define VIZ_SDL_SDL_HOST_SERVICES_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/figures/geometry.h>
#include <mne/viz/views/input_event.h>

#include <SDL3/SDL.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz::sdl::detail
//=============================================================================================================

namespace mne::viz::sdl::detail
{

/**
 * @brief The system pointer shapes of SDL, created on first use and kept until destruction.
 *
 * @since 3.0.0
 */
class SDLCursors
{
public:
    SDLCursors() = default;
    ~SDLCursors();

    SDLCursors(const SDLCursors&) = delete;
    SDLCursors& operator=(const SDLCursors&) = delete;

    /**
     * Shows a pointer shape.
     *
     * @param[in] shape     The shape.
     */
    void set(CursorShape shape);

private:
    std::array<SDL_Cursor*, 12> m_cursors{}; /**< One per CursorShape. */
};

/**
 * @param[in] shape     A pointer shape of mne_viz.
 *
 * @return SDL's system cursor for it.
 *
 * @since 3.0.0
 */
SDL_SystemCursor system_cursor_of(CursorShape shape);

/**
 * Puts text on the clipboard.
 *
 * @param[in] text  UTF-8 text.
 *
 * @since 3.0.0
 */
void set_sdl_clipboard_text(const std::string& text);

/**
 * @return The text on the clipboard, UTF-8; empty if there is none.
 *
 * @since 3.0.0
 */
std::string sdl_clipboard_text();

/**
 * Starts or stops text input (and the input method's composition) for a window.
 *
 * @param[in] window    The window.
 * @param[in] active    Whether text is entered.
 * @param[in] caret     Where the caret is, in logical units, so the input method shows its window next to it.
 *
 * @return Whether SDL accepted the request.
 *
 * @since 3.0.0
 */
bool set_sdl_text_input(SDL_Window* window, bool active, const Rect& caret);

/**
 * @param[in] text  UTF-8 text, e.g. of SDL_EVENT_TEXT_INPUT; nullptr for none.
 *
 * @return Its code points.
 *
 * @since 3.0.0
 */
std::vector<char32_t> code_points_of(const char* text);

/**
 * @param[in] text      UTF-8 text.
 * @param[in] bytes     Leading bytes to count, e.g. a cursor position of an input method's composition.
 *
 * @return The number of code points in the first @p bytes bytes.
 *
 * @since 3.0.0
 */
int code_points_in(const char* text, int bytes);

} // namespace mne::viz::sdl::detail

#endif // VIZ_SDL_SDL_HOST_SERVICES_H
