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
 * SDLGPURenderer (Metal, Vulkan) or, without a GPU device, by the software renderer of mne_viz and shown as an SDL
 * texture; both draw only the damage of a frame. The host gives views the native file dialogs, the clipboard,
 * the system's pointer shapes and HiDPI per window; SDL's dummy video driver runs it headless.
 */

#ifndef VIZ_SDL_SDL_HOST_H
#define VIZ_SDL_SDL_HOST_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "viz_sdl_global.h"
#include <mne/viz/figures/font_library.h>
#include <mne/viz/gpu/software_renderer.h>
#include <mne/viz/host/render_surface.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

struct SDL_Window;
struct SDL_Cursor;
struct SDL_GPUDevice;

//=============================================================================================================
// DEFINE NAMESPACE mne::viz::sdl
//=============================================================================================================

namespace mne::viz::sdl
{

//=============================================================================================================
/**
 * @brief An SDL3 window that hosts a SurfaceClient.
 *
 * @snippet ex_viz_sdl/main.cpp sdl_host_usage
 *
 * @since 3.0.0
 */
class VIZSDLSHARED_EXPORT SDLHost : public RenderSurface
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

    //=========================================================================================================
    /**
     * @return Whether the window could be opened.
     *
     * @since 3.0.0
     */
    bool is_open() const;

    //=========================================================================================================
    /**
     * @return Whether frames are drawn with the GPU (SDLGPURenderer) rather than the software renderer.
     *
     * @since 3.0.0
     */
    bool uses_gpu() const
    {
        return m_device != nullptr;
    }

    //=========================================================================================================
    /**
     * @return What draws the frames, e.g. "gpu metal/msl" or "software".
     *
     * @since 3.0.0
     */
    std::string renderer_name() const;

    //=========================================================================================================
    /**
     * @return SDL's message when the window could not be opened.
     *
     * @since 3.0.0
     */
    const std::string& error() const
    {
        return m_error;
    }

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
     * is reached.
     *
     * @param[in] client        The view to show; attached for the duration of the call.
     * @param[in] before_frame  Called with the clock before each frame, e.g. to stream new data in.
     *
     * @return The number of frames drawn.
     *
     * @since 3.0.0
     */
    int run(RenderSurfaceClient& client, const std::function<void(std::int64_t)>& before_frame = {});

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
    int open_window(RenderSurfaceClient& client, const std::string& title, int width, int height);

    //=========================================================================================================
    /**
     * Closes a window opened by open_window(); its client is detached at once, the window goes after the current
     * event. The closed handler is not called.
     *
     * @param[in] id    The window.
     *
     * @since 3.0.0
     */
    void close_window(int id);

    //=========================================================================================================
    /**
     * Sets a handler called when the user closes a window opened by open_window(), e.g. to dock a tile again.
     *
     * @param[in] handler   Called with the window's id after it closed.
     *
     * @since 3.0.0
     */
    void set_window_closed_handler(std::function<void(int id)> handler);

    //=========================================================================================================
    /**
     * @return The number of windows opened by open_window() and still open.
     *
     * @since 3.0.0
     */
    int window_count() const;

    //=========================================================================================================
    /**
     * Ends run() before its next frame, e.g. from @c before_frame when the application is done; the window stays
     * open until the host is destroyed.
     *
     * @since 3.0.0
     */
    void close()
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
    double last_frame_ms() const
    {
        return m_lastFrameMs;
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
    struct Output;
    struct ExtraWindow;
    struct PendingDialog;

    bool dispatch(RenderSurfaceClient& client);
    bool open_output(Output& output, const std::string& title, int width, int height);
    void present(Output& output, RenderSurfaceClient& client);
    ExtraWindow* extra_window(std::uint32_t sdl_id);
    void update_extra_windows(std::int64_t now);
    void remove_closed_windows();
    void finish_dialogs();
    bool set_text_input_of(SDL_Window* window, bool active, const Rect& caret);

    Options m_options;
    std::string m_error;
    SDL_GPUDevice* m_device = nullptr;
    std::unique_ptr<Output> m_main;
    SDL_Window* m_window = nullptr;
    std::array<SDL_Cursor*, 12> m_cursors{}; // one per CursorShape, created on first use
    RenderSurfaceSize m_size;
    std::function<bool(const KeyEvent&)> m_keyHandler;
    bool m_updateRequested = true;
    bool m_closeRequested = false;
    std::vector<std::unique_ptr<ExtraWindow>> m_extraWindows;
    std::function<void(int)> m_windowClosed;
    int m_nextWindow = 1;
    double m_lastFrameMs = 0.0;
    std::mutex m_dialogMutex;
    std::vector<std::unique_ptr<PendingDialog>> m_dialogs;
};

} // namespace mne::viz::sdl

#endif // VIZ_SDL_SDL_HOST_H
