//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sdl_tray.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    SDLTrayIcon: a viz::TrayIcon on SDL3's trays.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "sdl_tray.h"

#include <SDL3/SDL.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <deque>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** An RGBA surface with the pixels of @p image; nullptr for an empty image. */
SDL_Surface* surface_of(const Image& image)
{
    if (image.width <= 0 || image.height <= 0 || image.rgba.size() < static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height) * 4U) {
        return nullptr;
    }
    SDL_Surface* surface = SDL_CreateSurface(image.width, image.height, SDL_PIXELFORMAT_RGBA32);
    if (surface == nullptr) {
        return nullptr;
    }
    const auto row = static_cast<std::size_t>(image.width) * 4U;
    for (int y = 0; y < image.height; ++y) {
        std::memcpy(static_cast<std::uint8_t*>(surface->pixels) + static_cast<std::size_t>(y) * static_cast<std::size_t>(surface->pitch),
                    image.rgba.data() + static_cast<std::size_t>(y) * row, row);
    }
    return surface;
}

/** The tray of SDL3 with the entries of a TrayIconOptions::menu. */
class SDLTrayIcon final : public TrayIcon
{
public:
    SDLTrayIcon() = default;

    ~SDLTrayIcon() override
    {
        if (m_tray != nullptr) {
            SDL_DestroyTray(m_tray);
        }
        if (m_surface != nullptr) {
            SDL_DestroySurface(m_surface);
        }
        if (m_video) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
        }
    }

    SDLTrayIcon(const SDLTrayIcon&) = delete;
    SDLTrayIcon& operator=(const SDLTrayIcon&) = delete;
    SDLTrayIcon(SDLTrayIcon&&) = delete;
    SDLTrayIcon& operator=(SDLTrayIcon&&) = delete;

    bool open(const TrayIconOptions& options)
    {
        // A program of the menu bar only: no Dock icon and no menu of its own on macOS
        SDL_SetHint(SDL_HINT_MAC_BACKGROUND_APP, "1");
        if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
            return false;
        }
        m_video = true;
        m_wake = SDL_RegisterEvents(1);
        m_surface = surface_of(options.icon);
        m_tray = SDL_CreateTray(m_surface, options.tooltip.c_str());
        if (m_tray == nullptr) {
            return false;
        }
        set_menu(options.menu);
        return true;
    }

    void set_menu(const std::vector<TrayMenuItem>& items) override
    {
        SDL_TrayMenu* menu = SDL_GetTrayMenu(m_tray);
        if (menu == nullptr) {
            menu = SDL_CreateTrayMenu(m_tray);
        }
        if (menu == nullptr) {
            return;
        }
        int count = 0;
        const SDL_TrayEntry** entries = SDL_GetTrayEntries(menu, &count);
        // Removing invalidates the list: the first again and again
        for (int i = 0; i < count && entries != nullptr; ++i) {
            int left = 0;
            const SDL_TrayEntry** now = SDL_GetTrayEntries(menu, &left);
            if (left == 0 || now == nullptr) {
                break;
            }
            SDL_RemoveTrayEntry(const_cast<SDL_TrayEntry*>(now[0])); // NOLINT(cppcoreguidelines-pro-type-const-cast): SDL hands its own entries out as const
        }
        m_slots.clear();
        for (const TrayMenuItem& item : items) {
            if (item.id.empty()) {
                SDL_InsertTrayEntryAt(menu, -1, nullptr, SDL_TRAYENTRY_BUTTON);
                continue;
            }
            SDL_TrayEntry* entry = SDL_InsertTrayEntryAt(menu, -1, item.label.c_str(), SDL_TRAYENTRY_BUTTON | (item.enabled ? 0U : SDL_TRAYENTRY_DISABLED));
            if (entry == nullptr) {
                continue;
            }
            m_slots.push_back(std::make_unique<Slot>(Slot{this, item.id}));
            SDL_SetTrayEntryCallback(entry, &SDLTrayIcon::chosen, m_slots.back().get());
        }
    }

    void set_tooltip(const std::string& tooltip) override
    {
        SDL_SetTrayTooltip(m_tray, tooltip.c_str());
    }

    void set_icon(const Image& icon) override
    {
        SDL_Surface* surface = surface_of(icon);
        if (surface == nullptr) {
            return;
        }
        SDL_SetTrayIcon(m_tray, surface);
        if (m_surface != nullptr) {
            SDL_DestroySurface(m_surface);
        }
        m_surface = surface;
    }

    std::optional<std::string> wait(std::chrono::milliseconds timeout) override
    {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (m_chosen.empty()) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
            if (left <= 0) {
                break;
            }
            // Sleeps in the platform's event loop until an event (a click on the menu wakes it) or the time is up
            SDL_Event event;
            if (SDL_WaitEventTimeout(&event, static_cast<Sint32>(std::min<std::int64_t>(left, std::numeric_limits<Sint32>::max()))) && event.type == SDL_EVENT_QUIT) {
                return std::string("quit");
            }
        }
        if (m_chosen.empty()) {
            return std::nullopt;
        }
        std::string id = std::move(m_chosen.front());
        m_chosen.pop_front();
        return id;
    }

private:
    struct Slot
    {
        SDLTrayIcon* owner = nullptr;
        std::string id;
    };

    static void SDLCALL chosen(void* userdata, SDL_TrayEntry* /*entry*/)
    {
        const auto* slot = static_cast<const Slot*>(userdata);
        slot->owner->m_chosen.push_back(slot->id);
        if (slot->owner->m_wake != 0) {
            SDL_Event event{};
            event.type = slot->owner->m_wake;
            SDL_PushEvent(&event);
        }
    }

    SDL_Tray* m_tray = nullptr;
    SDL_Surface* m_surface = nullptr;
    bool m_video = false;
    Uint32 m_wake = 0;
    std::vector<std::unique_ptr<Slot>> m_slots;
    std::deque<std::string> m_chosen;
};

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::unique_ptr<TrayIcon> mne::viz::sdl::make_tray_icon(const TrayIconOptions& options)
{
    auto tray = std::make_unique<SDLTrayIcon>();
    if (!tray->open(options)) {
        return nullptr;
    }
    return tray;
}
