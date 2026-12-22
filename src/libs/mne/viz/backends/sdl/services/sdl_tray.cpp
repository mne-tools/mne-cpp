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

#include "sdl_tray_p.h"

#include <SDL3/SDL.h>
#if defined(__APPLE__)
#include <objc/message.h>
#include <objc/runtime.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne::viz::sdl::detail;

//=============================================================================================================

SDL_Surface* mne::viz::sdl::detail::tray_surface(const Image& image)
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

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

#if defined(__APPLE__)
/** Sends a message of the Objective-C runtime: SDL offers neither template images nor activation. */
template<typename Result, typename... Arguments>
Result send(id receiver, const char* selector, Arguments... arguments)
{
    return reinterpret_cast<Result (*)(id, SEL, Arguments...)>(objc_msgSend)(receiver, sel_registerName(selector), arguments...); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): objc_msgSend is called with the selector's signature
}

/** The application object of Cocoa. */
id shared_application()
{
    return send<id>(reinterpret_cast<id>(objc_getClass("NSApplication")), "sharedApplication"); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): a class is an object
}

/** The buttons of the menu bar below @p view (a status bar window's content holds them in a container view). */
void collect_status_buttons(id view, Class button, std::vector<id>& found)
{
    if (view == nullptr) {
        return;
    }
    if (send<bool>(view, "isKindOfClass:", button)) {
        found.push_back(view);
        return;
    }
    const id subviews = send<id>(view, "subviews");
    const auto count = send<unsigned long>(subviews, "count");
    for (unsigned long i = 0; i < count; ++i) {
        collect_status_buttons(send<id>(subviews, "objectAtIndex:", i), button, found);
    }
}

/**
 * Marks the images of this process's buttons in the menu bar as template images, which macOS tints for light and dark
 * menu bars (SDL_CreateTray() shows the image as it is); setting the image again refreshes the copies of the item on
 * the other displays.
 */
void mark_menu_bar_templates()
{
    const Class button = objc_getClass("NSStatusBarButton");
    if (button == nullptr) {
        return;
    }
    const id windows = send<id>(shared_application(), "windows");
    const auto count = send<unsigned long>(windows, "count");
    std::vector<id> buttons;
    for (unsigned long i = 0; i < count; ++i) {
        collect_status_buttons(send<id>(send<id>(windows, "objectAtIndex:", i), "contentView"), button, buttons);
    }
    for (const id view : buttons) {
        if (const id image = send<id>(view, "image"); image != nullptr) {
            send<void>(image, "setTemplate:", true);
            send<void>(view, "setImage:", image);
        }
    }
}
#endif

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
        // A program of the menu bar only: no Dock icon and no menu of its own on macOS; a window's program keeps both
        if (!SDL_WasInit(SDL_INIT_VIDEO)) {
            SDL_SetHint(SDL_HINT_MAC_BACKGROUND_APP, "1");
        }
        if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
            return false;
        }
        m_video = true;
        // Without a desktop (SDL's dummy and offscreen drivers: tests, servers) there is no tray
        const std::string_view driver = SDL_GetCurrentVideoDriver() != nullptr ? SDL_GetCurrentVideoDriver() : "";
        if (driver == "dummy" || driver == "offscreen") {
            return false;
        }
        m_events.emplace();
        m_monochrome = options.monochrome;
        m_surface = tray_surface(options.icon);
        m_tray = SDL_CreateTray(m_surface, options.tooltip.c_str());
        if (m_tray == nullptr) {
            return false;
        }
        mark_templates();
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
            m_slots.push_back(std::make_unique<Slot>(Slot{*m_events, item.id}));
            SDL_SetTrayEntryCallback(entry, &SDLTrayIcon::chosen, m_slots.back().get());
        }
    }

    void set_tooltip(const std::string& tooltip) override
    {
        SDL_SetTrayTooltip(m_tray, tooltip.c_str());
    }

    void set_icon(const Image& icon) override
    {
        SDL_Surface* surface = tray_surface(icon);
        if (surface == nullptr) {
            return;
        }
        SDL_SetTrayIcon(m_tray, surface);
        mark_templates();
        if (m_surface != nullptr) {
            SDL_DestroySurface(m_surface);
        }
        m_surface = surface;
    }

    void show_windows() override
    {
        int count = 0;
        SDL_Window** windows = SDL_GetWindows(&count);
        for (int i = 0; i < count && windows != nullptr; ++i) {
            if ((SDL_GetWindowFlags(windows[i]) & SDL_WINDOW_MINIMIZED) != 0) {
                SDL_RestoreWindow(windows[i]);
            }
            SDL_ShowWindow(windows[i]);
            SDL_RaiseWindow(windows[i]);
        }
        SDL_free(windows);
#if defined(__APPLE__)
        // A click in the menu bar does not activate the program
        send<void>(shared_application(), "activateIgnoringOtherApps:", true);
#endif
    }

    std::optional<std::string> wait(std::chrono::milliseconds timeout) override
    {
        return m_events->wait(timeout);
    }

private:
    void mark_templates() const
    {
#if defined(__APPLE__)
        if (m_monochrome) {
            mark_menu_bar_templates();
        }
#endif
    }

    struct Slot
    {
        TrayEvents& events;
        std::string id;
    };

    static void SDLCALL chosen(void* userdata, SDL_TrayEntry* /*entry*/)
    {
        const auto* slot = static_cast<const Slot*>(userdata);
        slot->events.choose(slot->id);
    }

    SDL_Tray* m_tray = nullptr;
    SDL_Surface* m_surface = nullptr;
    bool m_video = false;
    bool m_monochrome = false;
    std::optional<TrayEvents> m_events;
    std::vector<std::unique_ptr<Slot>> m_slots;
};

bool has_windows()
{
    int count = 0;
    SDL_Window** windows = SDL_GetWindows(&count);
    SDL_free(windows);
    return count > 0;
}

/**
 * Waits up to @p timeout for a click on the menu without a window (the background process): SDL_WaitEventTimeout()
 * then polls every millisecond, which costs a little CPU all the time. On macOS it sleeps in Cocoa's event queue
 * until an event comes (a click opens the menu at once), elsewhere it looks ten times a second.
 *
 * @return Whether SDL was asked to quit.
 */
bool wait_without_windows(std::chrono::milliseconds timeout)
{
#if defined(__APPLE__)
    const id date = send<id>(reinterpret_cast<id>(objc_getClass("NSDate")), "dateWithTimeIntervalSinceNow:", static_cast<double>(timeout.count()) / 1000.0); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): a class is an object
    const id mode = send<id>(reinterpret_cast<id>(objc_getClass("NSString")), "stringWithUTF8String:", "kCFRunLoopDefaultMode");                             // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): NSDefaultRunLoopMode
    const id application = shared_application();
    if (const id event = send<id>(application, "nextEventMatchingMask:untilDate:inMode:dequeue:", std::numeric_limits<unsigned long>::max(), date, mode, true); event != nullptr) {
        send<void>(application, "sendEvent:", event);
    }
#else
    SDL_Delay(static_cast<Uint32>(std::clamp<std::int64_t>(timeout.count(), 0, 100)));
#endif
    SDL_PumpEvents();
    SDL_Event event{};
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_EVENT_QUIT) {
            return true;
        }
    }
    return false;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

TrayEvents::TrayEvents()
: m_wake(SDL_RegisterEvents(1))
{
}

//=============================================================================================================

void TrayEvents::choose(const std::string& id)
{
    m_chosen.push_back(id);
    if (m_wake != 0) {
        SDL_Event event{};
        event.type = m_wake;
        SDL_PushEvent(&event);
    }
}

//=============================================================================================================

std::optional<std::string> TrayEvents::wait(std::chrono::milliseconds timeout)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (m_chosen.empty()) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        if (left <= 0) {
            break;
        }
        if (has_windows()) {
            // Sleeps in the platform's event loop until an event (a click on the menu wakes it) or the time is up
            SDL_Event event{};
            if (SDL_WaitEventTimeout(&event, static_cast<Sint32>(std::min<std::int64_t>(left, std::numeric_limits<Sint32>::max()))) && event.type == SDL_EVENT_QUIT) {
                return std::string("quit");
            }
        } else if (wait_without_windows(std::chrono::milliseconds(left))) {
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
