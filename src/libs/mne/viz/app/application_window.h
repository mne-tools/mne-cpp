//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     application_window.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ApplicationWindow: the interface the window of an MNE-CPP application implements, so the shared frame
 *           (D49) runs it in any viz::WorkbenchHost and serves its ui.* control endpoint.
 */

#ifndef VIZ_APPLICATION_WINDOW_H
#define VIZ_APPLICATION_WINDOW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/json.h>
#include <mne/viz/figures/display_list.h>
#include <mne/viz/figures/text_metrics.h>
#include <mne/viz/figures/theme.h>
#include <mne/viz/host/render_surface.h>
#include <mne/viz/viz_global.h>
#include <mne/viz/workbench/command_palette.h>
#include <mne/viz/workbench/popup_menu.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

class TileWorkspace;
class WindowLayout;

//=============================================================================================================
/**
 * @brief What the host of an application window does for it: rebuild native menus, close the window.
 *
 * @since 3.0.0
 */
struct ApplicationHostHooks
{
    std::function<void()> menus_changed; /**< Rebuild native menus from ApplicationWindow::menus(). */
    std::function<void()> close;         /**< Close the window now. */
};

//=============================================================================================================
/**
 * @brief The window of an MNE-CPP application as the shared frame sees it (D49): a root surface client with a
 * workspace of tiles, menus and commands, a close request, a frame loop and the queries of its control endpoint
 * (inspect, screenshot). run_application_window() hosts it in a viz::WorkbenchHost of any backend; WindowEndpoint serves
 * ui.inspect, ui.screenshot, ui.invoke, ui.commands and the layout commands (ui.tiles.*) on it. MNE Scan's ScanWindow and the generic ApplicationFrame
 * implement it.
 *
 * Every method is called on the window's thread (the host's run loop), except post(), which any thread may call.
 *
 * @snippet ex_viz_application/main.cpp screenshot_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT ApplicationWindow
{
public:
    ApplicationWindow() = default;
    virtual ~ApplicationWindow();

    ApplicationWindow(const ApplicationWindow&) = delete;
    ApplicationWindow& operator=(const ApplicationWindow&) = delete;
    ApplicationWindow(ApplicationWindow&&) = delete;
    ApplicationWindow& operator=(ApplicationWindow&&) = delete;

    //=========================================================================================================
    /** @return The client the host shows in its main window. @since 3.0.0 */
    [[nodiscard]] virtual RenderSurfaceClient& root() = 0;

    //=========================================================================================================
    /** @return Where the shell lies in root(): below a drawn menu bar, else at the origin. @since 3.0.0 */
    [[nodiscard]] virtual Point shell_origin() const;

    //=========================================================================================================
    /** @return The workspace of tiles; the host shows detached tiles in windows of their own. @since 3.0.0 */
    [[nodiscard]] virtual TileWorkspace& workspace() = 0;

    //=========================================================================================================
    /** @return The window management: the tiles of each step, hidden tiles, side panel and inspector mode. @since 3.0.0 */
    [[nodiscard]] virtual WindowLayout& window_layout() = 0;

    //=========================================================================================================
    /** @return The application's name in titles and reports, e.g. "MNE Scan". @since 3.0.0 */
    [[nodiscard]] virtual std::string title() const = 0;

    //=========================================================================================================
    /**
     * Wires the window to its host; empty hooks disconnect it.
     *
     * @param[in] hooks     What the host does for the window.
     *
     * @since 3.0.0
     */
    virtual void set_host(ApplicationHostHooks hooks) = 0;

    //=========================================================================================================
    /** Starts what the window needs once it is hosted, e.g. its control endpoint. @since 3.0.0 */
    virtual void start() = 0;

    //=========================================================================================================
    /**
     * Advances the window by one frame of its host: runs posted tasks, reads new data, animates.
     *
     * @param[in] now_ms    The host's clock in milliseconds.
     *
     * @since 3.0.0
     */
    virtual void update(std::int64_t now_ms) = 0;

    //=========================================================================================================
    /**
     * Runs a command as the user would by a menu, the palette or a shortcut.
     *
     * @param[in] command   The command id.
     *
     * @return Whether the window knows the command (it ran it, asked for what it needs, or said it does not apply
     *         now); ui.invoke refuses one it does not know.
     *
     * @since 3.0.0
     */
    virtual bool trigger(const std::string& command) = 0;

    //=========================================================================================================
    /** @return The menu bar, for hosts with native menus. @since 3.0.0 */
    [[nodiscard]] virtual std::vector<MenuItemDescription> menus() const = 0;

    //=========================================================================================================
    /** @return The entries of the command palette: the commands ui.invoke runs. @since 3.0.0 */
    [[nodiscard]] virtual std::vector<PaletteEntry> palette_entries() const = 0;

    //=========================================================================================================
    /**
     * The user asks to close the window.
     *
     * @return Whether it may close now; false if it asks first and closes through ApplicationHostHooks::close.
     *
     * @since 3.0.0
     */
    virtual bool request_close() = 0;

    //=========================================================================================================
    /** @return The theme the window is drawn in. @since 3.0.0 */
    [[nodiscard]] virtual const Theme& theme() const = 0;

    //=========================================================================================================
    /**
     * Switches between the dark and the light theme.
     *
     * @param[in] dark  Whether to draw in the dark theme.
     *
     * @since 3.0.0
     */
    virtual void set_dark(bool dark) = 0;

    //=========================================================================================================
    /** @return The window as JSON for ui.inspect: at least "tiles": [{"id", ...}]. @since 3.0.0 */
    [[nodiscard]] virtual JSONObject inspect() = 0;

    //=========================================================================================================
    /**
     * Draws the window or a tile offscreen through the software renderer.
     *
     * @param[in] tile      A tile, an undocked one as its window with its title bar; empty for the whole window.
     * @param[in] width     Width in logical units; 0 for the current size.
     * @param[in] height    Height in logical units; 0 for the current size.
     * @param[in] ratio     Device pixels per logical unit.
     *
     * @return The image, or nothing for an unknown tile.
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual std::optional<Image> screenshot(const std::string& tile = {}, int width = 0, int height = 0, double ratio = 1.0) = 0;

    //=========================================================================================================
    /**
     * Runs a task on the window's thread at its next update(); any thread may call it.
     *
     * @param[in] task  The task.
     *
     * @since 3.0.0
     */
    virtual void post(std::function<void()> task) = 0;

    //=========================================================================================================
    /**
     * The effects of a command of the window that is no entry of the endpoint's registry, e.g. one of the service MNE
     * Scan's window runs as its operator, so that ui.invoke refuses an agent what the grant does not cover.
     *
     * @param[in] command   A command of the window (ui.commands).
     *
     * @return Its effects (CommandEffect bits), or nothing for a command of the window itself (it configures it).
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual std::optional<std::uint32_t> command_effects(const std::string& command) const;

    //=========================================================================================================
    /** @return Whether the window takes files dropped on it (drop_files()); false by default. @since 3.0.0 */
    [[nodiscard]] virtual bool accepts_drops() const;

    //=========================================================================================================
    /**
     * The user dropped files on the window, e.g. from the file manager; ui.drop does it for scripts and agents.
     *
     * @param[in] files     The files in the order dropped.
     *
     * @return Whether the window took them; false by default.
     *
     * @since 3.0.0
     */
    virtual bool drop_files(const std::vector<std::filesystem::path>& files);

    //=========================================================================================================
    /** @return Whether the last frame the root drew had no damage; false by default. @since 3.0.0 */
    [[nodiscard]] virtual bool last_frame_unchanged() const;

    //=========================================================================================================
    /**
     * @return The kinds of frames the frame statistics (--stats) tell apart, in the order of the report; by default
     *         "unchanged" and "other".
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual std::vector<std::string> frame_kinds() const;

    //=========================================================================================================
    /**
     * @return The kind of the frame just drawn, one of frame_kinds(); by default "unchanged" for a frame without
     *         damage, else "other".
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual std::string frame_kind() const;

    //=========================================================================================================
    /**
     * @return The commands the last trigger() started that compute on in the background (ApplicationFrame:
     *         Application::start()), as their jobs; each is reported once. None by default.
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual std::vector<std::string> take_started_jobs();

    //=========================================================================================================
    /**
     * Waits for jobs to end, off the window's thread (whose updates end them); ui.invoke waits so for the commands it
     * started.
     *
     * @param[in] jobs      The jobs of take_started_jobs().
     * @param[in] timeout   How long to wait for all of them.
     *
     * @return Each job then (JobStatus::to_json()); none by default.
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual JSONArray wait_for_jobs(const std::vector<std::string>& jobs, std::chrono::milliseconds timeout);
};

//=============================================================================================================
/**
 * Draws a window's root, or one of its tiles, offscreen through the software renderer and gives the client back the
 * size its host gave it: what ApplicationWindow::screenshot() does in every window of the frame.
 *
 * @param[in] root          The window's root client.
 * @param[in] workspace     Its workspace, for a tile.
 * @param[in] metrics       The text metrics the window draws with.
 * @param[in] host          The size the host gave the root; empty before the window was shown.
 * @param[in] tile          A tile, an undocked one as its window with its title bar; empty for the whole window.
 * @param[in] width         Width in logical units; 0 for the host's (the tile's) size, else 1600 (800, 900 undocked).
 * @param[in] height        Height in logical units; 0 for the host's (the tile's) size, else 1000 (600).
 * @param[in] ratio         Device pixels per logical unit.
 *
 * @return The image, or nothing for an unknown tile or one without content.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT std::optional<Image> render_window_image(RenderSurfaceClient& root, TileWorkspace& workspace, const TextMetrics& metrics,
                                                          const RenderSurfaceSize& host, const std::string& tile, int width, int height, double ratio);

//=============================================================================================================
/**
 * @param[in] image     An RGBA image of mne_viz, e.g. a screenshot.
 * @param[in] software  The "Software" text of the PNG file, e.g. "MNE Scan".
 *
 * @return The bytes of a PNG file of the image without alpha.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT std::vector<std::uint8_t> png_of(const Image& image, std::string_view software);

} // namespace mne::viz

#endif // VIZ_APPLICATION_WINDOW_H
