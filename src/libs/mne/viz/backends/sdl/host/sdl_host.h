//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sdl_host.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    SDLHost shows mne_viz views in SDL3 windows: one main window and further windows in the same loop.
 *
 * SDLHost opens an SDL3 window, translates SDL mouse, wheel, key and text-input (IME) events to the input events of
 * mne_viz and hands them to a SurfaceClient. Each frame the client describes is executed on the GPU by
 * SDLGPURenderer (Metal, Direct3D 12, Vulkan) or, without a GPU device, by the software renderer of mne_viz and shown as an SDL
 * texture; both draw only the damage of a frame. The host gives views the native file dialogs, the clipboard,
 * the system's pointer shapes and HiDPI per window; SDL's dummy video driver runs it headless. As a WorkbenchHost it
 * runs whole applications such as MNE Scan (`mne_scan --backend sdl`): on macOS their menus are the native menu bar
 * (NSMenu, arranged as Apple's guidelines expect them), elsewhere the application draws them; the close request of the
 * main window may be vetoed, and further windows show detached tiles.
 */

#ifndef VIZ_SDL_SDL_HOST_H
#define VIZ_SDL_SDL_HOST_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/sdl/viz_sdl_global.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/display_list.h>
#include <mne/viz/host/render_surface.h>
#include <mne/viz/workbench/workbench_host.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <mutex>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz::sdl
//=============================================================================================================

namespace mne::viz::sdl
{

namespace detail
{
class MacMenuBarView;
}

//=============================================================================================================
/**
 * @brief An SDL3 window that hosts a SurfaceClient.
 *
 * @snippet ex_viz_sdl/main.cpp sdl_host_usage
 *
 * @since 3.0.0
 */
class VIZSDLSHARED_EXPORT SDLHost : public RenderSurface, public WorkbenchHost
{
public:
    //=========================================================================================================
    /** How frames are drawn. */
    enum class Rendering
    {
        Automatic, /**< With the GPU when a device is available, else with the software renderer; the environment
                        variable MNE_VIZ_SDL_RENDERING=software or =gpu chooses instead. */
        GPU,       /**< With SDLGPURenderer; the window does not open without a GPU device. */
        Software   /**< With the software renderer of mne_viz. */
    };

    /**
     * @brief Window and loop settings.
     */
    struct Options
    {
        std::string title = "MNE-CPP";                                   /**< Window title. */
        int width = 1000;                                                /**< Initial width in logical units. */
        int height = 640;                                                /**< Initial height in logical units. */
        int frame_limit = -1;                                            /**< Frames to draw before run() returns; -1 runs until the window closes. */
        std::shared_ptr<const FontSource> fonts = FontLibrary::shared(); /**< Fonts of the text; nullptr for the bitmap font. */
        Rendering rendering = Rendering::Automatic;                      /**< How frames are drawn. @since 3.0.0 */
        Image icon;                                                      /**< Icon of the windows, RGBA; empty for SDL's. @since 3.0.0 */
        std::string application;                                         /**< Name of the application in the menu bar of macOS ("About MNE Browse", "Quit MNE Browse"); empty for the title. @since 3.0.0 */
    };

    //=========================================================================================================
    /**
     * Initialises SDL's video subsystem and opens the window. Check is_open() afterwards.
     *
     * @param[in] options   Window and loop settings.
     *
     * @since 3.0.0
     */
    explicit SDLHost(Options options);

    //=========================================================================================================
    /**
     * Closes the window and shuts SDL down.
     *
     * @since 3.0.0
     */
    ~SDLHost() override;

    SDLHost(const SDLHost&) = delete;
    SDLHost& operator=(const SDLHost&) = delete;
    SDLHost(SDLHost&&) = delete;
    SDLHost& operator=(SDLHost&&) = delete;

    //=========================================================================================================
    /**
     * @return Whether the window could be opened.
     *
     * @since 3.0.0
     */
    [[nodiscard]] bool is_open() const override;

    //=========================================================================================================
    /**
     * @return Whether frames are drawn with the GPU (SDLGPURenderer) rather than the software renderer.
     *
     * @since 3.0.0
     */
    bool uses_gpu() const;

    //=========================================================================================================
    /**
     * @return What draws the frames, e.g. "gpu metal/msl", "gpu direct3d12/dxil" or "software".
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::string renderer_name() const override;

    //=========================================================================================================
    /**
     * @return The version of the SDL library in use, e.g. "3.2.28".
     *
     * @since 3.0.0
     */
    static std::string sdl_version();

    //=========================================================================================================
    /**
     * @return SDL's message when the window could not be opened.
     *
     * @since 3.0.0
     */
    [[nodiscard]] const std::string& error() const override
    {
        return m_error;
    }

    //=========================================================================================================
    /**
     * @return Whether the menus are shown natively: on macOS, in its menu bar; elsewhere SDL has none and the
     *         application draws its menu bar itself (WorkbenchRoot).
     *
     * @since 3.0.0
     */
    [[nodiscard]] bool native_menus() const override;

    //=========================================================================================================
    /**
     * Shows the menus in the menu bar of macOS, arranged as Apple's guidelines expect them: the application menu
     * (About, Settings…, Services, Hide, Hide Others, Show All, Quit), Edit with the application's Undo and Redo and
     * the text fields' Cut, Copy, Paste and Select All, the application's menus, Window (Minimize, Zoom, the
     * application's entries, Bring All to Front, the windows) and Help with the search field of macOS. Shortcuts become
     * key equivalents (Ctrl is ⌘), check marks and enabled states follow every call. A chosen entry runs its command
     * on the thread of run(), before the next frame. Elsewhere the menus are ignored.
     *
     * @param[in] menus     The menus.
     *
     * @since 3.0.0
     */
    void set_menus(const std::vector<MenuItemDescription>& menus) override;

    //=========================================================================================================
    /**
     * Sets a handler that sees key presses before the client, e.g. for the application's shortcuts.
     *
     * @param[in] handler   Returns whether it used the key; Escape closes the window when nobody uses it.
     *
     * @since 3.0.0
     */
    void set_key_handler(std::function<bool(const KeyEvent&)> handler);

    //=========================================================================================================
    /**
     * Shows @p client and runs the event loop until the window closes, Escape is pressed or the frame limit
     * is reached. Closing the window or Escape ask the close handler (set_close_handler()) first; while it
     * refuses, the loop runs on.
     *
     * In WebAssembly the browser's event loop runs the turns, one per animation frame (emscripten_set_main_loop),
     * and run() does not return: what the caller keeps on its stack lives on with the page. When the loop ends,
     * the page is told so (Module.onApplicationEnded); Escape does not end the loop in the browser.
     *
     * @param[in] client        The view to show; attached for the duration of the call.
     * @param[in] before_frame  Called with the clock before each frame, e.g. to stream new data in.
     *
     * @return The number of frames drawn.
     *
     * @since 3.0.0
     */
    int run(RenderSurfaceClient& client, const std::function<void(std::int64_t)>& before_frame = {}) override;

    //=========================================================================================================
    /**
     * Opens another window in the same event loop, e.g. for a tile detached from a workbench. It may be called
     * before or during run(); the window is drawn and gets its input while run() runs.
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
    int open_window(RenderSurfaceClient& client, const std::string& title, int width, int height) override;

    //=========================================================================================================
    /**
     * Closes a window opened by open_window(); its client is detached at once, the window goes after the current
     * event. The closed handler is not called.
     *
     * @param[in] id    The window.
     *
     * @since 3.0.0
     */
    void close_window(int id) override;

    /** @return The names of the displays of SDL, unique among them; empty before the window opened. @since 3.0.0 */
    [[nodiscard]] std::vector<std::string> screens() const override;

    /** @param[in] id A window of open_window(), also one closed in this event. @return Its display, position and size. @since 3.0.0 */
    [[nodiscard]] std::optional<WindowPlacement> window_placement(int id) const override;

    /** @param[in] id A window of open_window(). @param[in] placement Where it goes. @return Whether SDL moved it. @since 3.0.0 */
    bool place_window(int id, const WindowPlacement& placement) override;

    //=========================================================================================================
    /**
     * Runs @p task in the event loop of run() before the next frame; safe to call from any thread.
     *
     * @param[in] task  What to run.
     *
     * @since 3.0.0
     */
    void post(std::function<void()> task) override;

    //=========================================================================================================
    /**
     * @return The number of windows opened by open_window() and still open.
     *
     * @since 3.0.0
     */
    int window_count() const;

    //=========================================================================================================
    /**
     * Ends run() before its next frame without asking the close handler, e.g. from @c before_frame when the
     * application is done; before run() it makes the next run() return at once. The window stays open until the
     * host is destroyed.
     *
     * @since 3.0.0
     */
    void close() override
    {
        m_closeRequested = true;
    }

    //=========================================================================================================
    /**
     * @return The size of the window as the client last saw it; zero before the first frame of run().
     *
     * @since 3.0.0
     */
    const RenderSurfaceSize& size() const
    {
        return m_size;
    }

    //=========================================================================================================
    /**
     * @return The milliseconds the last frame of the main window took to build, draw and present.
     *
     * @since 3.0.0
     */
    [[nodiscard]] double last_frame_ms() const override
    {
        return m_lastFrameMs;
    }

    //=========================================================================================================
    /**
     * @return The number of frames the main window has drawn since the host was made.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::int64_t frame_count() const override
    {
        return m_frameCount;
    }

    void request_update() override;
    void set_cursor(CursorShape shape) override;
    std::int64_t now_ms() const override;

    //=========================================================================================================
    /**
     * Shows SDL's native file dialog (SDL_ShowFileDialogWithProperties), modal for the main window.
     *
     * @param[in] request   What to choose.
     * @param[in] done      Called from the event loop of run() with the chosen paths.
     *
     * @return Whether the dialog was asked for; false before the window opened.
     *
     * @since 3.0.0
     */
    bool show_file_dialog(const FileDialogRequest& request, FileDialogCallback done) override;

    //=========================================================================================================
    /**
     * Puts text on the system clipboard (SDL_SetClipboardText).
     *
     * @param[in] text  UTF-8 text.
     *
     * @since 3.0.0
     */
    void set_clipboard_text(const std::string& text) override;

    //=========================================================================================================
    /**
     * @return The text on the system clipboard.
     *
     * @since 3.0.0
     */
    std::string clipboard_text() const override;

    //=========================================================================================================
    /**
     * Turns the input methods of the main window on or off and places their candidate window at the caret.
     * Text input is on while run() runs, so typed characters arrive as text; turning it off sends printable keys
     * as key presses.
     *
     * @param[in] active    Whether text is being edited.
     * @param[in] caret     The caret in logical units.
     *
     * @since 3.0.0
     */
    void set_text_input(bool active, const Rect& caret) override;

private:
    struct Native;
    struct Output;
    struct ExtraWindow;
    struct PendingDialog;

    /** What one turn of the event loop did. */
    enum class Turn
    {
        Drawn, /**< A frame of the main window was drawn. */
        Idle,  /**< Nothing changed: the loop may wait for input. */
        Ended  /**< The loop ends: the window closed, close() was called or the frame limit was reached. */
    };

    struct BrowserLoop;

    void begin_run(RenderSurfaceClient& client);
    Turn turn(RenderSurfaceClient& client, const std::function<void(std::int64_t)>& before_frame, int& frames);
    void end_run(RenderSurfaceClient& client);
    static void browser_turn(void* host);
    bool dispatch(RenderSurfaceClient& client);
    bool open_output(Output& output, const std::string& title, int width, int height);
    void present(Output& output, RenderSurfaceClient& client);
    ExtraWindow* extra_window(std::uint32_t sdl_id);
    void update_extra_windows(std::int64_t now);
    void remove_closed_windows();
    void finish_dialogs();
    void run_posted();
    bool set_text_input_of(Output& output, bool active, const Rect& caret);
    void send_edit_key(char32_t key);

    Options m_options;
    std::string m_error;
    std::unique_ptr<Native> m_native; // the SDL objects: GPU device and cursors
    std::unique_ptr<Output> m_main;
    RenderSurfaceSize m_size;
    std::function<bool(const KeyEvent&)> m_keyHandler;
    bool m_updateRequested = true;
    bool m_closeRequested = false;
    std::vector<std::unique_ptr<ExtraWindow>> m_extraWindows;
    std::vector<std::filesystem::path> m_dropped; /**< The files of a drop until it completes. */
    int m_nextWindow = 1;
    double m_lastFrameMs = 0.0;
    std::int64_t m_frameCount = 0;
    std::mutex m_postMutex;
    std::vector<std::function<void()>> m_posted;
    std::mutex m_dialogMutex;
    std::vector<std::unique_ptr<PendingDialog>> m_dialogs;
    std::unique_ptr<BrowserLoop> m_browserLoop;        /**< What the browser's event loop runs (WebAssembly). */
    std::unique_ptr<detail::MacMenuBarView> m_menuBar; /**< The menu bar of macOS; nullptr elsewhere and on SDL's dummy driver. */
    RenderSurfaceClient* m_running = nullptr;          /**< The client of the main window while run() runs. */
    bool m_altAlone = false;                           /**< Alt is held and no other key was pressed since. */
};

//=============================================================================================================
/**
 * Makes the SDL host of an application window (`--backend sdl`): the registration of the sdl backend that
 * mne_add_application() compiles into every application built with SDL3 (D43, D49).
 *
 * @param[in] options   Title and size of the main window.
 *
 * @return The host; SDLHost::is_open() says whether its window opened.
 *
 * @since 3.0.0
 */
VIZSDLSHARED_EXPORT std::unique_ptr<WorkbenchHost> make_workbench_host(const WorkbenchHostOptions& options);

} // namespace mne::viz::sdl

#endif // VIZ_SDL_SDL_HOST_H
