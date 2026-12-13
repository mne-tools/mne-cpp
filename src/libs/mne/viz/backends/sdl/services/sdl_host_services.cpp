//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sdl_host_services.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Implementation of the host services of mne_viz_sdl.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "sdl_host_services.h"
#if defined(__EMSCRIPTEN__)
#include "sdl_browser_services.h"
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne::viz::sdl::detail;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

SDLCursors::~SDLCursors()
{
    for (SDL_Cursor* cursor : m_cursors) {
        SDL_DestroyCursor(cursor);
    }
}

//=============================================================================================================

void SDLCursors::set(CursorShape shape)
{
    const auto index = static_cast<std::size_t>(shape);
    if (index >= m_cursors.size()) {
        return;
    }
    if (!m_cursors[index]) {
        m_cursors[index] = SDL_CreateSystemCursor(system_cursor_of(shape));
    }
    SDL_SetCursor(m_cursors[index]);
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

SDL_SystemCursor mne::viz::sdl::detail::system_cursor_of(CursorShape shape)
{
    switch (shape) {
        case CursorShape::SizeHorizontal:
            return SDL_SYSTEM_CURSOR_EW_RESIZE;
        case CursorShape::SizeVertical:
            return SDL_SYSTEM_CURSOR_NS_RESIZE;
        case CursorShape::SizeAll:
            return SDL_SYSTEM_CURSOR_MOVE;
        case CursorShape::Text:
            return SDL_SYSTEM_CURSOR_TEXT;
        case CursorShape::Pointer:
            return SDL_SYSTEM_CURSOR_POINTER;
        case CursorShape::Crosshair:
            return SDL_SYSTEM_CURSOR_CROSSHAIR;
        case CursorShape::Wait:
            return SDL_SYSTEM_CURSOR_WAIT;
        case CursorShape::Busy:
            return SDL_SYSTEM_CURSOR_PROGRESS;
        case CursorShape::Forbidden:
            return SDL_SYSTEM_CURSOR_NOT_ALLOWED;
        case CursorShape::SizeDiagonalDown:
            return SDL_SYSTEM_CURSOR_NWSE_RESIZE;
        case CursorShape::SizeDiagonalUp:
            return SDL_SYSTEM_CURSOR_NESW_RESIZE;
        case CursorShape::Default:
            break;
    }
    return SDL_SYSTEM_CURSOR_DEFAULT;
}

//=============================================================================================================

void mne::viz::sdl::detail::set_sdl_clipboard_text(const std::string& text)
{
#if defined(__EMSCRIPTEN__)
    set_browser_clipboard_text(text);
#else
    SDL_SetClipboardText(text.c_str());
#endif
}

//=============================================================================================================

std::string mne::viz::sdl::detail::sdl_clipboard_text()
{
#if defined(__EMSCRIPTEN__)
    return browser_clipboard_text();
#else
    char* text = SDL_GetClipboardText();
    std::string result = text ? text : "";
    SDL_free(text);
    return result;
#endif
}

//=============================================================================================================

bool mne::viz::sdl::detail::set_sdl_text_input(SDL_Window* window, bool active, const Rect& caret)
{
    if (!window) {
        return false;
    }
    if (!active) {
        return SDL_StopTextInput(window);
    }
    const SDL_Rect area{static_cast<int>(std::lround(caret.x)), static_cast<int>(std::lround(caret.y)), static_cast<int>(std::lround(caret.width)),
                        static_cast<int>(std::lround(caret.height))};
    SDL_SetTextInputArea(window, &area, 0);
    return SDL_StartTextInput(window);
}

//=============================================================================================================

std::vector<char32_t> mne::viz::sdl::detail::code_points_of(const char* text)
{
    std::vector<char32_t> result;
    for (const auto* p = reinterpret_cast<const unsigned char*>(text); p && *p;) {
        const unsigned char lead = *p++;
        const int continuation = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2
            : lead >= 0xC0                                       ? 1
                                                                 : 0;
        char32_t c = continuation == 0 ? lead : lead & (0x3F >> continuation);
        for (int i = 0; i < continuation && (*p & 0xC0) == 0x80; ++i) {
            c = (c << 6) | (*p++ & 0x3F);
        }
        result.push_back(c);
    }
    return result;
}

//=============================================================================================================

int mne::viz::sdl::detail::code_points_in(const char* text, int bytes)
{
    int count = 0;
    for (int i = 0; text && i < bytes && text[i] != 0; ++i) {
        count += (static_cast<unsigned char>(text[i]) & 0xC0) != 0x80 ? 1 : 0;
    }
    return count;
}
