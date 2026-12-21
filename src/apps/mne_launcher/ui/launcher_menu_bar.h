//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     launcher_menu_bar.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    LauncherMenuBar: MNE-CPP's icon in the menu bar (macOS) or the tray (Windows, Linux) while MNE Launcher's
 *           window is open, and the images of the icon.
 *
 * D63: the launcher is managed from its icon, which shows whenever it runs, exactly once per person. The background
 * process owns the icon while it runs (its state file names a live process); otherwise the window's process shows
 * it. The window looks once a second and takes the icon or gives it up, so turning the background process on or off
 * in the settings moves the icon without a second one. When the window closes with the background process on, it
 * hands the icon over: it starts the process (only the process, nothing is registered at login), whose icon stays.
 */

#ifndef MNE_LAUNCHER_MENU_BAR_H
#define MNE_LAUNCHER_MENU_BAR_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <launcher_service.h>

#include <mne/engine/engine.h>
#include <mne/viz/viz.h>
#include <mne/viz/workbench/tray_icon.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @param[in] badge        With the dot that says updates are there.
 * @param[in] monochrome   The template image of the macOS menu bar (black, the outline of the brain with its facets,
 *                         44 x 44 for 22 points); else the brain in its colours for the tray of Windows and Linux
 *                         (64 x 64).
 *
 * @return The icon, RGBA.
 *
 * @since 3.0.0
 */
viz::Image launcher_tray_image(bool badge, bool monochrome);

/** @return Whether this desktop's icon is monochrome: the template image of the macOS menu bar. @since 3.0.0 */
bool launcher_tray_monochrome() noexcept;

//=============================================================================================================
/**
 * @param[in] state   What the menu shows.
 *
 * @return The tooltip, the icon (with the badge while there are updates) and the menu (launcher_menu()) of MNE-CPP's
 *         icon on this desktop.
 *
 * @since 3.0.0
 */
viz::TrayIconOptions launcher_tray_options(const LauncherMenuState& state);

//=============================================================================================================
/**
 * @brief MNE-CPP's icon while the window is open, unless the background process shows it.
 *
 * @since 3.0.0
 */
class LauncherMenuBar
{
public:
    using Choose = std::function<void(const std::string& id)>;

    //=========================================================================================================
    /**
     * @param[in] trays        The tray icons of the backends (application_trays()), the first that makes one wins.
     * @param[in] background   The background process's files, program and how to start it.
     * @param[in] choose       Receives the id of the entry chosen (launcher_menu()).
     *
     * @since 3.0.0
     */
    LauncherMenuBar(std::span<const viz::TrayBackend> trays, std::shared_ptr<const LauncherBackgroundControl> background, Choose choose);
    ~LauncherMenuBar();
    LauncherMenuBar(const LauncherMenuBar&) = delete;
    LauncherMenuBar& operator=(const LauncherMenuBar&) = delete;
    LauncherMenuBar(LauncherMenuBar&&) = delete;
    LauncherMenuBar& operator=(LauncherMenuBar&&) = delete;

    /** @param[in] state What the menu shows; the icon shows it at once. @since 3.0.0 */
    void set_state(LauncherMenuState state);

    //=========================================================================================================
    /**
     * Once a frame: once a second takes the icon or gives it up to the background process, and hands an entry chosen
     * to choose().
     *
     * @param[in] now_ms   The time of the frame.
     *
     * @since 3.0.0
     */
    void update(std::int64_t now_ms);

    /** @return Whether this process shows the icon. @since 3.0.0 */
    [[nodiscard]] bool shown() const noexcept;

    /** Brings the window to the front. @since 3.0.0 */
    void show_windows();

    //=========================================================================================================
    /**
     * The window closes: the icon goes; with the background process on and not running, the process is started and
     * shows the icon from now on.
     *
     * @return Whether the background process was started.
     *
     * @since 3.0.0
     */
    bool leave();

private:
    void show();
    [[nodiscard]] bool background_runs() const;

    std::vector<viz::TrayBackend> m_trays;
    std::shared_ptr<const LauncherBackgroundControl> m_background;
    Choose m_choose;
    LauncherMenuState m_state;
    std::vector<BackgroundMenuItem> m_menu;
    std::unique_ptr<viz::TrayIcon> m_icon;
    std::int64_t m_looked = std::numeric_limits<std::int64_t>::min();
};

} // namespace mne

#endif // MNE_LAUNCHER_MENU_BAR_H
