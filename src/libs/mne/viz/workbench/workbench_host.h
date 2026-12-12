//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     workbench_host.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    WorkbenchHost: what an application window needs from a toolkit, without naming one (D43).
 *
 * An application drawn by mne_viz (a WorkbenchShell with its TileWorkspace, or any RenderSurfaceClient) runs in a
 * host: the Qt backend (qt::QtWorkbenchHost) or the SDL backend (sdl::SDLHost). The application writes its window
 * logic once against this interface - the run loop, windows for detached tiles, menus, the close request it may
 * veto, frame times - and chooses the backend at runtime. The RenderSurface services (file dialogs, clipboard,
 * cursors, text input) stay on the surface the client is attached to.
 */

#ifndef VIZ_WORKBENCH_HOST_H
#define VIZ_WORKBENCH_HOST_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "popup_menu.h"
#include <mne/viz/viz_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

class RenderSurfaceClient;
class TextMetrics;
class TileWorkspace;

//=============================================================================================================
/**
 * @brief How a WorkbenchHost opens its main window.
 *
 * @snippet ex_brain_scene/brain_scene_window.cpp window_host_usage
 *
 * @since 3.0.0
 */
struct WorkbenchHostOptions
{
    std::string application{"MNE-CPP"}; /**< Name of the application, e.g. for the menu bar of macOS. */
    std::string title{"MNE-CPP"};       /**< Title of the main window. */
    int width = 1600;                   /**< Initial width of the main window in logical units. */
    int height = 1000;                  /**< Initial height of the main window in logical units. */
    std::filesystem::path icon{};       /**< A PNG for the application's icon; empty, or ignored by hosts that cannot read it. */
};

//=============================================================================================================
/**
 * @brief Where a window lies: its screen, its top left corner relative to the screen's and its size, in logical
 * units. A WindowLayout keeps it for the windows of undocked tiles per step and opens them there again on a screen
 * that is still connected.
 *
 * @snippet ex_viz_workbench/main.cpp window_placement_usage
 *
 * @since 3.0.0
 */
struct WindowPlacement
{
    std::string screen; /**< The name of its screen (WorkbenchHost::screens()), e.g. "DELL U2720Q"; empty if unknown. */
    int x = 0;          /**< Left edge from the screen's left edge. */
    int y = 0;          /**< Top edge from the screen's top edge. */
    int width = 0;      /**< Width. */
    int height = 0;     /**< Height. */
    bool operator==(const WindowPlacement&) const = default;
};

//=============================================================================================================
/**
 * Whether the running executable sits in a macOS application bundle. The Dock then shows the bundle's icon (.icns,
 * in the shape of macOS icons), and hosts do not replace it by WorkbenchHostOptions::icon.
 *
 * @return True inside `<name>.app/Contents/MacOS`, false elsewhere and on other platforms.
 *
 * @since 3.0.0
 */
[[nodiscard]] VIZSHARED_EXPORT bool runs_in_macos_bundle();

//=============================================================================================================
/**
 * @brief A toolkit that shows an application drawn by mne_viz: its main window, windows of detached tiles, menus and
 * the close request.
 *
 * Backends implement the virtual functions and report what the user does through run_command(), may_close() and
 * window_closed(); the handlers, the windows of detached tiles and their docking are kept here once for all of them.
 *
 * @snippet ex_viz_workbench/main.cpp workbench_host_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT WorkbenchHost
{
public:
    //=========================================================================================================
    /**
     * Creates a host without handlers.
     *
     * @since 3.0.0
     */
    WorkbenchHost();

    //=========================================================================================================
    /**
     * Destroys the host; a workspace shown by show_detached_tiles() must have been disconnected first.
     *
     * @since 3.0.0
     */
    virtual ~WorkbenchHost();

    WorkbenchHost(const WorkbenchHost&) = delete;
    WorkbenchHost& operator=(const WorkbenchHost&) = delete;
    WorkbenchHost(WorkbenchHost&&) = delete;
    WorkbenchHost& operator=(WorkbenchHost&&) = delete;

    //=========================================================================================================
    /**
     * @return Whether the main window could be opened.
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual bool is_open() const = 0;

    //=========================================================================================================
    /**
     * @return What went wrong when the main window could not be opened; empty otherwise.
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual const std::string& error() const = 0;

    //=========================================================================================================
    /**
     * @return What draws the frames, e.g. "gpu metal/msl", "software" or "QRhi Metal".
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual std::string renderer_name() const = 0;

    //=========================================================================================================
    /**
     * @return Whether the host shows the menus of set_menus() natively; otherwise the application draws its menu
     *         itself, e.g. with WorkbenchShell's application menu.
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual bool native_menus() const = 0;

    //=========================================================================================================
    /**
     * Builds the native menus; hosts without native menus ignore them. Each top-level description is a menu, its
     * children are the entries; choosing one calls the command handler with its id.
     *
     * @param[in] menus     The menus; they replace the previous ones.
     *
     * @since 3.0.0
     */
    virtual void set_menus(const std::vector<MenuItemDescription>& menus) = 0;

    //=========================================================================================================
    /**
     * Shows @p root in the main window and runs the event loop until the window closes: the user closed it and the
     * close handler agreed, or close() was called.
     *
     * @param[in] root  The client of the main window; attached for the duration of the call.
     * @param[in] tick  Called about every 16 ms with the host's clock in milliseconds, before the frame is drawn.
     *
     * @return The number of frames drawn in the main window.
     *
     * @since 3.0.0
     */
    virtual int run(RenderSurfaceClient& root, const std::function<void(std::int64_t now_ms)>& tick) = 0;

    //=========================================================================================================
    /**
     * Ends run() without asking the close handler, e.g. after the application asked the user itself; before run()
     * it makes run() return at once.
     *
     * @since 3.0.0
     */
    virtual void close() = 0;

    //=========================================================================================================
    /**
     * Opens another window in the same event loop, e.g. for a detached tile.
     *
     * @param[in] client    The view to show; it outlives the window or the window is closed first.
     * @param[in] title     Title of the window.
     * @param[in] width     Width in logical units.
     * @param[in] height    Height in logical units.
     *
     * @return An id of the window (greater than 0), or 0 if it could not be opened.
     *
     * @since 3.0.0
     */
    virtual int open_window(RenderSurfaceClient& client, const std::string& title, int width, int height) = 0;

    //=========================================================================================================
    /**
     * Closes a window of open_window(); its client is detached at once. The window closed handler is not called.
     *
     * @param[in] id    The window.
     *
     * @since 3.0.0
     */
    virtual void close_window(int id) = 0;

    /** @return The names of the screens connected now, unique among them (a second monitor of a model gets " (2)"); empty if the host cannot tell (the default). @since 3.0.0 */
    [[nodiscard]] virtual std::vector<std::string> screens() const;

    /** @param[in] id A window of open_window(), also one just closed. @return Where it lies; nothing if the host cannot tell (the default). @since 3.0.0 */
    [[nodiscard]] virtual std::optional<WindowPlacement> window_placement(int id) const;

    /** Moves and resizes a window of open_window(), kept on its screen. @param[in] id The window. @param[in] placement Where it goes, on one of screens(). @return Whether the host moved it; false where it cannot (the default). @since 3.0.0 */
    virtual bool place_window(int id, const WindowPlacement& placement);

    //=========================================================================================================
    /**
     * Runs @p task on the host's thread after the current event, e.g. to destroy the view whose event handler asked
     * for it. Safe to call from any thread.
     *
     * @param[in] task  What to run.
     *
     * @since 3.0.0
     */
    virtual void post(std::function<void()> task) = 0;

    //=========================================================================================================
    /**
     * @return The milliseconds the last frame of the main window took. Hosts measure what they can: the SDL host
     *         building, drawing and presenting it, the Qt host building and recording it on the CPU.
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual double last_frame_ms() const = 0;

    //=========================================================================================================
    /**
     * @return The number of frames the main window has drawn since the host was made.
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual std::int64_t frame_count() const = 0;

    //=========================================================================================================
    /**
     * Sets what runs when a native menu entry is chosen.
     *
     * @param[in] handler   Receives the entry's command id.
     *
     * @since 3.0.0
     */
    void set_command_handler(std::function<void(const std::string& id)> handler);

    //=========================================================================================================
    /**
     * Sets who decides when the user closes the main window, e.g. to ask before a recording would end.
     *
     * @param[in] handler   Returns whether the window may close now; without a handler it closes.
     *
     * @since 3.0.0
     */
    void set_close_handler(std::function<bool()> handler);

    //=========================================================================================================
    /**
     * Sets a handler called when the user closes a window of open_window() that is not a detached tile's.
     *
     * @param[in] handler   Called with the window's id after it closed.
     *
     * @since 3.0.0
     */
    void set_window_closed_handler(std::function<void(int id)> handler);

    //=========================================================================================================
    /**
     * Sets what runs when the user drops files on the main window, e.g. from the file manager.
     *
     * @param[in] handler   Receives the files in the order dropped; empty: the window takes no drops.
     *
     * @since 3.0.0
     */
    void set_drop_handler(std::function<void(const std::vector<std::filesystem::path>& files)> handler);

    /** @return Whether a drop handler is set, so the window takes files dropped on it. @since 3.0.0 */
    [[nodiscard]] bool accepts_drops() const noexcept;

    //=========================================================================================================
    /**
     * Shows the tiles that @p workspace detaches in windows of their own and docks a tile again when its window
     * closes or its header asks for it. Chains to the workspace's detach and redock callbacks, so set them first.
     *
     * @param[in] workspace     The workspace, not owned; nullptr closes the windows, docks their tiles and
     *                          disconnects it. Disconnect before the workspace or the host is destroyed.
     * @param[in] metrics       Text metrics for the detached views, e.g. those of the main window; nullptr keeps
     *                          theirs.
     *
     * @since 3.0.0
     */
    void show_detached_tiles(TileWorkspace* workspace, const TextMetrics* metrics = nullptr);

    //=========================================================================================================
    /**
     * @param[in] tile  A tile id.
     *
     * @return The id of the window showing the detached tile, or 0 if it is docked.
     *
     * @since 3.0.0
     */
    [[nodiscard]] int detached_tile_window(const std::string& tile) const;

    /** @param[in] tile A tile id. @return Where the window of the detached tile lies, else where it lay when it closed last; nothing if unknown. @since 3.0.0 */
    [[nodiscard]] std::optional<WindowPlacement> tile_window_placement(const std::string& tile) const;

    /** Closes the window of a detached tile and docks it now; not from the window's own event handler (redock_requested docks afterwards there). @param[in] tile The tile. @return Whether it had a window. @since 3.0.0 */
    bool dock_tile(const std::string& tile);

protected:
    //=========================================================================================================
    /**
     * Backends call it when the user chose a native menu entry.
     *
     * @param[in] id    The entry's command id.
     *
     * @since 3.0.0
     */
    void run_command(const std::string& id);

    //=========================================================================================================
    /**
     * Backends call it when the user wants to close the main window.
     *
     * @return Whether the window may close: the close handler's answer, true without one.
     *
     * @since 3.0.0
     */
    [[nodiscard]] bool may_close();

    //=========================================================================================================
    /**
     * Backends call it when the user dropped files on the main window.
     *
     * @param[in] files     The files, local paths, in the order dropped.
     *
     * @since 3.0.0
     */
    void files_dropped(const std::vector<std::filesystem::path>& files);

    //=========================================================================================================
    /**
     * Backends call it after the user closed a window of open_window(); a detached tile is docked again.
     *
     * @param[in] id    The window.
     *
     * @since 3.0.0
     */
    void window_closed(int id);

private:
    std::function<void(const std::string&)> m_commandHandler;
    std::function<bool()> m_closeHandler;
    std::function<void(int)> m_windowClosedHandler;
    std::function<void(const std::vector<std::filesystem::path>&)> m_dropHandler;
    TileWorkspace* m_workspace = nullptr;
    const TextMetrics* m_tileMetrics = nullptr;
    std::function<void(const std::string&)> m_previousDetach;
    std::function<void(const std::string&)> m_previousRedock;
    std::map<std::string, int> m_tileWindows;
    std::map<std::string, WindowPlacement> m_tilePlacements; /**< Where windows of tiles lay when they closed. */
};

} // namespace mne::viz

#endif // VIZ_WORKBENCH_HOST_H
