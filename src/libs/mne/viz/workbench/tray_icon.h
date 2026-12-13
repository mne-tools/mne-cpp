//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     tray_icon.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    TrayIcon: an icon in the notification area (Windows, Linux) or the menu bar (macOS) with a menu, the
 *           toolkit-free interface a backend implements.
 *
 * T28.4. A program without a window (MNE Launcher's background process) shows an icon whose menu offers a few
 * actions; it waits for a choice with wait(), which sleeps until one is made or the time is up, so the program uses
 * no CPU while nothing happens. A program with a window (MNE Launcher's window) asks with wait(0) once a frame, while
 * its window's event loop delivers the clicks. A backend makes one with its make_tray_icon() (the SDL backend with SDL_CreateTray;
 * nullptr where the backend or the desktop has none); mne_add_application() lists them in application_trays().
 */

#ifndef VIZ_TRAY_ICON_H
#define VIZ_TRAY_ICON_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/figures/display_list.h>
#include <mne/viz/viz_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief An entry of the menu of a tray icon.
 *
 * @since 3.0.0
 */
struct TrayMenuItem
{
    std::string id{};    /**< What wait() returns when it is chosen; empty for a separator. */
    std::string label{}; /**< What it says. */
    bool enabled = true; /**< Whether it can be chosen. */
};

//=============================================================================================================
/**
 * @brief The icon and its menu.
 *
 * @since 3.0.0
 */
struct TrayIconOptions
{
    std::string tooltip{};            /**< Shown over the icon. */
    Image icon{};                     /**< The icon, e.g. 64 x 64 RGBA; empty for the backend's default. */
    std::vector<TrayMenuItem> menu{}; /**< The menu, top to bottom. */
    bool monochrome = false;          /**< The icon is black with alpha, for the menu bar of macOS, which tints it for light and dark (a template image); also for set_icon(). @since 3.0.0 */
};

//=============================================================================================================
/**
 * @brief An icon in the notification area or the menu bar.
 *
 * Every member is called on the thread that made it (macOS draws menus on the main thread only).
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT TrayIcon
{
public:
    TrayIcon() = default;
    virtual ~TrayIcon();
    TrayIcon(const TrayIcon&) = delete;
    TrayIcon& operator=(const TrayIcon&) = delete;
    TrayIcon(TrayIcon&&) = delete;
    TrayIcon& operator=(TrayIcon&&) = delete;

    /** @param[in] items The menu, top to bottom; replaces the one shown. @since 3.0.0 */
    virtual void set_menu(const std::vector<TrayMenuItem>& items) = 0;

    /** @param[in] tooltip Shown over the icon. @since 3.0.0 */
    virtual void set_tooltip(const std::string& tooltip) = 0;

    /** @param[in] icon The icon, RGBA. @since 3.0.0 */
    virtual void set_icon(const Image& icon) = 0;

    //=========================================================================================================
    /**
     * Sleeps until an entry of the menu is chosen or @p timeout is over.
     *
     * @param[in] timeout   The longest wait.
     *
     * @return The id of the entry chosen; nothing when the time is over.
     *
     * @since 3.0.0
     */
    virtual std::optional<std::string> wait(std::chrono::milliseconds timeout) = 0;

    /** Brings the windows of this process to the front, restoring minimized ones; by default nothing. @since 3.0.0 */
    virtual void show_windows();
};

//=============================================================================================================
/**
 * @brief How a backend makes a tray icon: its name and its make_tray_icon().
 *
 * @since 3.0.0
 */
struct TrayBackend
{
    std::string_view name;                                             /**< "qt" or "sdl". */
    std::unique_ptr<TrayIcon> (*make)(const TrayIconOptions& options); /**< Makes the icon; nullptr where there is none. */
};

//=============================================================================================================
/**
 * @return The tray icons of this executable's backends, the default first. Not part of mne_viz: defined by the
 *         registration file that mne_add_application() generates, as application_backends().
 *
 * @since 3.0.0
 */
std::span<const TrayBackend> application_trays();

} // namespace mne::viz

#endif // VIZ_TRAY_ICON_H
