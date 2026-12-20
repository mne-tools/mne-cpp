//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sdl_host.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Implementation of SDLHost.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "sdl_host.h"
#include <mne/viz/backends/sdl/renderer/sdl_gpu_renderer.h>
#include <mne/viz/backends/sdl/services/sdl_host_services.h>
#include <mne/viz/backends/sdl/services/sdl_mac_menus.h>
#if defined(__EMSCRIPTEN__)
#include <mne/viz/backends/sdl/services/sdl_browser_services.h>
#endif
#include <mne/viz/gpu/software_renderer.h>
#include <mne/base/log.h>
#include <mne/base/process.h>
#include <mne/base/string_utils.h>

#include <SDL3/SDL.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne::viz::sdl;
using mne::viz::sdl::detail::code_points_in;
using mne::viz::sdl::detail::code_points_of;

//=============================================================================================================
// DEFINE STATIC FUNCTIONS
//=============================================================================================================

namespace
{

#if defined(__EMSCRIPTEN__)
constexpr bool kBrowser = true; // one canvas, the page is the window, the browser's event loop drives the frames (D51)
#else
constexpr bool kBrowser = false;
#endif

/** A display of SDL with the name the host gives it, unique among the displays, and its bounds on the desktop. */
struct NamedDisplay
{
    SDL_DisplayID id = 0;
    std::string name;
    SDL_Rect bounds{};
};

/** @return The displays connected now; two of the same model are told apart by their number. */
std::vector<NamedDisplay> named_displays()
{
    std::vector<NamedDisplay> displays;
    int count = 0;
    SDL_DisplayID* ids = SDL_GetDisplays(&count);
    if (ids == nullptr) {
        return displays;
    }
    for (int i = 0; i < count; ++i) {
        SDL_Rect bounds{};
        if (!SDL_GetDisplayBounds(ids[i], &bounds)) {
            continue;
        }
        const char* raw = SDL_GetDisplayName(ids[i]);
        std::string name = raw != nullptr && raw[0] != '\0' ? std::string(raw) : std::format("Display {}", i + 1);
        const auto same = std::ranges::count_if(displays, [&name](const NamedDisplay& d) { return d.name == name || d.name.starts_with(name + " ("); });
        if (same > 0) {
            name += std::format(" ({})", same + 1);
        }
        displays.push_back(NamedDisplay{ids[i], std::move(name), bounds});
    }
    SDL_free(ids);
    return displays;
}

Modifier modifiers_of(SDL_Keymod mod)
{
    Modifier result = Modifier::None;
    if ((mod & SDL_KMOD_SHIFT) != 0) {
        result = result | Modifier::Shift;
    }
    if ((mod & SDL_KMOD_CTRL) != 0) {
        result = result | Modifier::Ctrl;
    }
    if ((mod & SDL_KMOD_ALT) != 0) {
        result = result | Modifier::Alt;
    }
    if ((mod & SDL_KMOD_GUI) != 0) {
        result = result | Modifier::Meta;
    }
    return result;
}

MouseButton button_of(std::uint8_t button)
{
    switch (button) {
        case SDL_BUTTON_LEFT:
            return MouseButton::Left;
        case SDL_BUTTON_RIGHT:
            return MouseButton::Right;
        case SDL_BUTTON_MIDDLE:
            return MouseButton::Middle;
        default:
            return MouseButton::None;
    }
}

MouseButtons buttons_of(SDL_MouseButtonFlags flags)
{
    MouseButtons result = MouseButtons::None;
    if ((flags & SDL_BUTTON_LMASK) != 0) {
        result = result | MouseButtons::Left;
    }
    if ((flags & SDL_BUTTON_RMASK) != 0) {
        result = result | MouseButtons::Right;
    }
    if ((flags & SDL_BUTTON_MMASK) != 0) {
        result = result | MouseButtons::Middle;
    }
    return result;
}

KeyEvent key_of(const SDL_KeyboardEvent& event, std::int64_t now)
{
    KeyEvent key;
    key.modifiers = modifiers_of(event.mod);
    key.timestamp_ms = now;
    switch (event.key) {
        case SDLK_ESCAPE:
            key.key = Key::Escape;
            break;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            key.key = Key::Return;
            break;
        case SDLK_TAB:
            key.key = Key::Tab;
            break;
        case SDLK_BACKSPACE:
            key.key = Key::Backspace;
            break;
        case SDLK_DELETE:
            key.key = Key::Delete;
            break;
        case SDLK_LEFT:
            key.key = Key::Left;
            break;
        case SDLK_RIGHT:
            key.key = Key::Right;
            break;
        case SDLK_UP:
            key.key = Key::Up;
            break;
        case SDLK_DOWN:
            key.key = Key::Down;
            break;
        case SDLK_HOME:
            key.key = Key::Home;
            break;
        case SDLK_END:
            key.key = Key::End;
            break;
        case SDLK_PAGEUP:
            key.key = Key::PageUp;
            break;
        case SDLK_PAGEDOWN:
            key.key = Key::PageDown;
            break;
        case SDLK_APPLICATION:
            key.key = Key::Menu;
            break;
        default:
            if (event.key >= SDLK_F1 && event.key <= SDLK_F12) {
                key.key = static_cast<Key>(static_cast<int>(Key::F1) + static_cast<int>(event.key - SDLK_F1));
                break;
            }
            // SDL names printable keys by their unshifted character; letters are reported in upper case
            if (event.key >= 0x20 && event.key < 0x7f) {
                key.key = Key::Character;
                key.character = (event.key >= 'a' && event.key <= 'z') ? event.key - 'a' + 'A' : event.key;
            }
            break;
    }
    return key;
}

// The size of a window in logical units and pixels
RenderSurfaceSize size_of(SDL_Window* window)
{
    RenderSurfaceSize size;
    SDL_GetWindowSize(window, &size.width, &size.height);
    SDL_GetWindowSizeInPixels(window, &size.pixel_width, &size.pixel_height);
    size.device_pixel_ratio = size.width > 0 ? static_cast<double>(size.pixel_width) / size.width : 1.0;
    return size;
}

SDLHost::Rendering rendering_of(SDLHost::Rendering requested)
{
    if (kBrowser) {
        // The software renderer draws into the canvas; a WebGPU GPUFrame renderer follows once measured necessary (D51)
        return SDLHost::Rendering::Software;
    }
    if (requested != SDLHost::Rendering::Automatic) {
        return requested;
    }
    const char* choice = SDL_getenv("MNE_VIZ_SDL_RENDERING");
    if (choice && SDL_strcasecmp(choice, "software") == 0) {
        return SDLHost::Rendering::Software;
    }
    if (choice && SDL_strcasecmp(choice, "gpu") == 0) {
        return SDLHost::Rendering::GPU;
    }
    return SDLHost::Rendering::Automatic;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

/** The SDL objects of the host, kept out of its header: the GPU device, the main window and the cursors. */
struct SDLHost::Native
{
    SDL_GPUDevice* device = nullptr;
    SDL_Window* window = nullptr;
    mne::viz::sdl::detail::SDLCursors cursors;
};

//=============================================================================================================

/** A window and what draws into it: SDLGPURenderer on the host's GPU device, or the software renderer and an SDL texture. */
struct SDLHost::Output
{
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    SDL_Texture* texture = nullptr;
    int textureWidth = 0;
    int textureHeight = 0;
    SoftwareRenderer software;
    std::unique_ptr<SDLGPURenderer> gpu;
    SDL_GPUDevice* device = nullptr;

    Output() = default;
    Output(const Output&) = delete;
    Output& operator=(const Output&) = delete;

    ~Output()
    {
        gpu.reset();
        if (device && window) {
            SDL_ReleaseWindowFromGPUDevice(device, window);
        }
        SDL_DestroyTexture(texture);
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
    }
};

//=============================================================================================================

/** A window opened by open_window(): its output and its surface. */
struct SDLHost::ExtraWindow : public RenderSurface
{
    ExtraWindow(SDLHost& owner, int window_id)
    : host(owner)
    , id(window_id)
    {
    }

    ~ExtraWindow() override
    {
        if (client) {
            client->attach(nullptr);
        }
    }

    ExtraWindow(const ExtraWindow&) = delete;
    ExtraWindow& operator=(const ExtraWindow&) = delete;

    void request_update() override
    {
        update = true;
    }

    void set_cursor(CursorShape shape) override
    {
        host.set_cursor(shape);
    }

    std::int64_t now_ms() const override
    {
        return host.now_ms();
    }

    bool show_file_dialog(const FileDialogRequest& request, FileDialogCallback done) override
    {
        return host.show_file_dialog(request, std::move(done));
    }

    void set_clipboard_text(const std::string& text) override
    {
        host.set_clipboard_text(text);
    }

    std::string clipboard_text() const override
    {
        return host.clipboard_text();
    }

    void set_text_input(bool active, const Rect& caret) override
    {
        host.set_text_input_of(output, active, caret);
    }

    SDLHost& host;
    int id = 0;
    Output output;
    RenderSurfaceSize size;
    RenderSurfaceClient* client = nullptr;
    bool update = true;
    bool closed = false;
};

//=============================================================================================================

/** The client and the frame callback of run() while the browser's event loop runs it. */
struct SDLHost::BrowserLoop
{
    RenderSurfaceClient* client = nullptr;
    const std::function<void(std::int64_t)>* before_frame = nullptr;
    int frames = 0;
};

//=============================================================================================================

/** A file dialog shown by SDL; SDL's callback may come on another thread, the result is handed over in run(). */
struct SDLHost::PendingDialog
{
    SDLHost* host = nullptr;
    FileDialogCallback done;
    std::vector<std::string> names;
    std::vector<std::string> patterns;
    std::vector<SDL_DialogFileFilter> filters;
    std::string title;
    std::string location;
    std::vector<std::string> paths;
    bool finished = false;

    static void SDLCALL callback(void* userdata, const char* const* filelist, int /*filter*/)
    {
        auto* dialog = static_cast<PendingDialog*>(userdata);
        const std::lock_guard<std::mutex> lock(dialog->host->m_dialogMutex);
        for (const char* const* file = filelist; file && *file; ++file) {
            dialog->paths.emplace_back(*file);
        }
        dialog->finished = true;
    }
};

//=============================================================================================================

SDLHost::SDLHost(Options options)
: m_options(std::move(options))
, m_native(std::make_unique<Native>())
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        m_error = SDL_GetError();
        return;
    }
#if defined(__EMSCRIPTEN__)
    detail::start_browser_services();
#endif
    const Rendering rendering = rendering_of(m_options.rendering);
    if (rendering != Rendering::Software) {
        m_native->device = SDL_CreateGPUDevice(SDLGPURenderer::shader_formats(), false, nullptr);
    }
    m_main = std::make_unique<Output>();
    if (!open_output(*m_main, m_options.title, m_options.width, m_options.height) && m_native->device && rendering != Rendering::GPU) {
        // No GPU for the window, e.g. on the dummy video driver: the software renderer draws
        m_main = std::make_unique<Output>();
        SDL_DestroyGPUDevice(m_native->device);
        m_native->device = nullptr;
        open_output(*m_main, m_options.title, m_options.width, m_options.height);
    }
    m_native->window = m_main->window;
    if (!is_open()) {
        m_error = SDL_GetError();
        return;
    }
    // The menu bar of macOS; SDL's dummy and offscreen drivers have none
    const char* driver = SDL_GetCurrentVideoDriver();
    if (driver != nullptr && SDL_strcmp(driver, "cocoa") == 0 && detail::MacMenuBarView::available()) {
        detail::MacMenuBarView::Callbacks callbacks;
        // Chosen while AppKit tracks the menu, inside SDL's event pump: the command runs before the next frame
        callbacks.command = [this](const std::string& id) {
            post([this, id]() { run_command(id); });
        };
        callbacks.edit_key = [this](char32_t key) {
            post([this, key]() { send_edit_key(key); });
        };
        m_menuBar = std::make_unique<detail::MacMenuBarView>(std::move(callbacks));
    }
}

//=============================================================================================================

SDLHost::~SDLHost()
{
    m_menuBar.reset();
    m_extraWindows.clear();
    m_main.reset();
    if (m_native->device) {
        SDL_DestroyGPUDevice(m_native->device);
    }
    {
        // Dialogs SDL has not answered keep their state, as SDL may still call back
        const std::lock_guard<std::mutex> lock(m_dialogMutex);
        for (std::unique_ptr<PendingDialog>& dialog : m_dialogs) {
            if (!dialog->finished) {
                static_cast<void>(dialog.release()); // NOLINT(bugprone-unused-return-value): SDL owns the dialog until it calls back
            }
        }
        m_dialogs.clear();
    }
    SDL_Quit();
}

//=============================================================================================================

bool SDLHost::is_open() const
{
    return m_main && m_main->window && (m_main->renderer || m_main->gpu);
}

//=============================================================================================================

bool SDLHost::uses_gpu() const
{
    return m_native->device != nullptr;
}

//=============================================================================================================

std::string SDLHost::sdl_version()
{
    const int version = SDL_GetVersion();
    return std::format("{}.{}.{}", SDL_VERSIONNUM_MAJOR(version), SDL_VERSIONNUM_MINOR(version), SDL_VERSIONNUM_MICRO(version));
}

//=============================================================================================================

std::string SDLHost::renderer_name() const
{
    if (m_main && m_main->gpu) {
        return "gpu " + m_main->gpu->backend_name();
    }
    return is_open() ? "software" : "";
}

//=============================================================================================================

bool SDLHost::open_output(Output& output, const std::string& title, int width, int height)
{
    // In the browser the canvas fills the page and follows its size and devicePixelRatio
    const SDL_WindowFlags fill = kBrowser ? SDL_WINDOW_FILL_DOCUMENT : 0;
    output.window = SDL_CreateWindow(title.c_str(), width, height, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | fill);
    if (!output.window) {
        return false;
    }
    if (!runs_in_macos_bundle() && !m_options.icon.rgba.empty() && m_options.icon.width > 0 && m_options.icon.height > 0) {
        Image icon = m_options.icon;
        if (SDL_Surface* surface = SDL_CreateSurfaceFrom(icon.width, icon.height, SDL_PIXELFORMAT_RGBA32, icon.rgba.data(), icon.width * 4)) {
            SDL_SetWindowIcon(output.window, surface);
            SDL_DestroySurface(surface);
        }
    }
    if (m_native->device) {
        if (!SDL_ClaimWindowForGPUDevice(m_native->device, output.window)) {
            return false;
        }
        output.device = m_native->device;
        output.gpu = std::make_unique<SDLGPURenderer>(m_native->device);
        output.gpu->set_fonts(m_options.fonts);
        return true;
    }
    // Any renderer only shows a texture; SDL's software renderer works without a GPU, e.g. on the dummy driver
    output.renderer = SDL_CreateRenderer(output.window, nullptr);
    if (!output.renderer) {
        output.renderer = SDL_CreateRenderer(output.window, SDL_SOFTWARE_RENDERER);
    }
    output.software.set_fonts(m_options.fonts);
    return output.renderer != nullptr;
}

//=============================================================================================================

void SDLHost::present(Output& output, RenderSurfaceClient& client)
{
    const RenderSurfaceSize size = size_of(output.window);
    if (output.gpu) {
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(output.device);
        if (!commands) {
            return;
        }
        SDL_GPUTexture* swapchain = nullptr;
        Uint32 width = 0;
        Uint32 height = 0;
        if (!SDL_WaitAndAcquireGPUSwapchainTexture(commands, output.window, &swapchain, &width, &height) || !swapchain) {
            // E.g. a minimised window: no frame is built, so the next one still knows its damage
            SDL_CancelGPUCommandBuffer(commands);
            return;
        }
        const double ratio = size.width > 0 ? static_cast<double>(width) / size.width : size.device_pixel_ratio;
        const GPUFrame frame = client.frame(SDLGPURenderer::frame_target(static_cast<int>(width), static_cast<int>(height), ratio));
        output.gpu->render(commands, frame, client.resources());
        output.gpu->present(commands, swapchain, static_cast<int>(width), static_cast<int>(height));
        SDL_SubmitGPUCommandBuffer(commands);
        return;
    }
    GPUFrameTarget target;
    target.pixel_width = size.pixel_width;
    target.pixel_height = size.pixel_height;
    target.device_pixel_ratio = size.device_pixel_ratio;
    const Image& image = output.software.redraw(client.frame(target), client.resources());
    if (image.width <= 0 || image.height <= 0) {
        return;
    }
    if (!output.texture || output.textureWidth != image.width || output.textureHeight != image.height) {
        SDL_DestroyTexture(output.texture);
        output.texture = SDL_CreateTexture(output.renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, image.width, image.height);
        output.textureWidth = image.width;
        output.textureHeight = image.height;
        SDL_UpdateTexture(output.texture, nullptr, image.rgba.data(), image.width * 4);
    } else {
        // Only the pixels drawn again go to the texture
        for (const GPURect& rect : output.software.redrawn()) {
            const SDL_Rect area{rect.x, rect.y, rect.width, rect.height};
            const std::size_t offset = (static_cast<std::size_t>(rect.y) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(rect.x)) * 4;
            SDL_UpdateTexture(output.texture, &area, image.rgba.data() + offset, image.width * 4);
        }
    }
    SDL_RenderClear(output.renderer);
    SDL_RenderTexture(output.renderer, output.texture, nullptr, nullptr);
    SDL_RenderPresent(output.renderer);
}

//=============================================================================================================

void SDLHost::set_key_handler(std::function<bool(const KeyEvent&)> handler)
{
    m_keyHandler = std::move(handler);
}

//=============================================================================================================

int SDLHost::run(RenderSurfaceClient& client, const std::function<void(std::int64_t)>& before_frame)
{
    if (!is_open()) {
        return 0;
    }
    begin_run(client);
#if defined(__EMSCRIPTEN__)
    // The browser's event loop calls browser_turn() once per animation frame; run() does not return, and the
    // caller's stack (and what lives on it) stays for the life of the page
    m_browserLoop = std::make_unique<BrowserLoop>(BrowserLoop{&client, &before_frame, 0});
    emscripten_set_main_loop_arg(&SDLHost::browser_turn, this, 0, false);
    detail::unwind_keeping_stack();
#else
    int frames = 0;
    for (Turn last = turn(client, before_frame, frames); last != Turn::Ended; last = turn(client, before_frame, frames)) {
        // An idle window waits for input instead of redrawing unchanged frames
        if (last == Turn::Idle) {
            SDL_WaitEventTimeout(nullptr, 16);
        }
    }
    end_run(client);
    return frames;
#endif
}

//=============================================================================================================

void SDLHost::begin_run(RenderSurfaceClient& client)
{
    m_running = &client;
    client.attach(this);
    // Typed text arrives as SDL_EVENT_TEXT_INPUT, in its case and with shifted and composed characters
    SDL_StartTextInput(m_native->window);
    m_size = RenderSurfaceSize{};
    m_updateRequested = true;
}

//=============================================================================================================

SDLHost::Turn SDLHost::turn(RenderSurfaceClient& client, const std::function<void(std::int64_t)>& before_frame, int& frames)
{
    if (m_closeRequested || (m_options.frame_limit >= 0 && frames >= m_options.frame_limit)) {
        return Turn::Ended;
    }
    // The user closed the main window or pressed Escape: the close handler may keep it open
    if (!dispatch(client) && may_close()) {
        return Turn::Ended;
    }
    finish_dialogs();
    run_posted();
    const std::int64_t now = now_ms();
    if (before_frame) {
        before_frame(now);
    }
    if (m_closeRequested) {
        return Turn::Ended;
    }

    // A window moved to a display of another pixel density gets another pixel size here
    const RenderSurfaceSize size = size_of(m_native->window);
    if (size.width != m_size.width || size.height != m_size.height || size.pixel_width != m_size.pixel_width) {
        m_size = size;
        client.resize(m_size);
        m_updateRequested = true;
    }

    if (client.tick(now)) {
        m_updateRequested = true;
    }
    // Without a limit an idle window draws nothing
    if (!m_updateRequested && m_options.frame_limit < 0) {
        update_extra_windows(now);
        remove_closed_windows();
        return Turn::Idle;
    }
    m_updateRequested = false;
    const std::uint64_t start = SDL_GetTicksNS();
    present(*m_main, client);
    m_lastFrameMs = static_cast<double>(SDL_GetTicksNS() - start) / 1.0e6;
    ++m_frameCount;
    update_extra_windows(now);
    remove_closed_windows();
    ++frames;
    return Turn::Drawn;
}

//=============================================================================================================

void SDLHost::end_run(RenderSurfaceClient& client)
{
    SDL_StopTextInput(m_native->window);
    client.attach(nullptr);
    m_running = nullptr;
    m_closeRequested = false;
}

//=============================================================================================================

void SDLHost::browser_turn([[maybe_unused]] void* host)
{
#if defined(__EMSCRIPTEN__)
    auto* self = static_cast<SDLHost*>(host);
    BrowserLoop& loop = *self->m_browserLoop;
    detail::poll_browser_downloads();
    const int drawn = loop.frames;
    const Turn last = self->turn(*loop.client, *loop.before_frame, loop.frames);
    if (drawn == 0 && loop.frames > 0) {
        detail::browser_first_frame();
    }
    if (last == Turn::Ended) {
        emscripten_cancel_main_loop();
        self->end_run(*loop.client);
        detail::browser_application_ended();
    }
#endif
}

//=============================================================================================================

void SDLHost::request_update()
{
    m_updateRequested = true;
}

//=============================================================================================================

void SDLHost::set_cursor(CursorShape shape)
{
    m_native->cursors.set(shape);
}

//=============================================================================================================

std::int64_t SDLHost::now_ms() const
{
    return static_cast<std::int64_t>(SDL_GetTicks());
}

//=============================================================================================================

bool SDLHost::show_file_dialog(const FileDialogRequest& request, FileDialogCallback done)
{
    // No dialog of the system for a test or a workflow run: the application asks in its own form instead
    if (!is_open() || !done || !may_open_externally()) {
        return false;
    }
    auto dialog = std::make_unique<PendingDialog>();
    dialog->host = this;
    dialog->done = std::move(done);
#if defined(__EMSCRIPTEN__)
    // The browser's file picker; the chosen files are copied into the in-memory file system (D51)
    PendingDialog* chosen = dialog.get();
    {
        const std::lock_guard<std::mutex> lock(m_dialogMutex);
        m_dialogs.push_back(std::move(dialog));
    }
    detail::show_browser_file_dialog(request, [this, chosen](const std::vector<std::string>& paths) {
        const std::lock_guard<std::mutex> lock(m_dialogMutex);
        chosen->paths = paths;
        chosen->finished = true;
    });
    return true;
#else
    dialog->title = request.title;
    dialog->location = request.location;
    dialog->names.reserve(request.filters.size());
    dialog->patterns.reserve(request.filters.size());
    for (const FileDialogFilter& filter : request.filters) {
        dialog->names.push_back(filter.name);
        dialog->patterns.push_back(filter.pattern);
    }
    dialog->filters.reserve(request.filters.size());
    for (std::size_t i = 0; i < request.filters.size(); ++i) {
        dialog->filters.push_back(SDL_DialogFileFilter{dialog->names[i].c_str(), dialog->patterns[i].c_str()});
    }
    const SDL_PropertiesID props = SDL_CreateProperties();
    if (!dialog->filters.empty()) {
        SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, dialog->filters.data());
        SDL_SetNumberProperty(props, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, static_cast<Sint64>(dialog->filters.size()));
    }
    SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, m_native->window);
    if (!dialog->location.empty()) {
        SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_LOCATION_STRING, dialog->location.c_str());
    }
    if (!dialog->title.empty()) {
        SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_TITLE_STRING, dialog->title.c_str());
    }
    SDL_SetBooleanProperty(props, SDL_PROP_FILE_DIALOG_MANY_BOOLEAN, request.many && request.kind == FileDialogRequest::Kind::Open);
    const SDL_FileDialogType type = request.kind == FileDialogRequest::Kind::Save ? SDL_FILEDIALOG_SAVEFILE
        : request.kind == FileDialogRequest::Kind::Folder                         ? SDL_FILEDIALOG_OPENFOLDER
                                                                                  : SDL_FILEDIALOG_OPENFILE;
    PendingDialog* pending = dialog.get();
    {
        const std::lock_guard<std::mutex> lock(m_dialogMutex);
        m_dialogs.push_back(std::move(dialog));
    }
    SDL_ShowFileDialogWithProperties(type, &PendingDialog::callback, pending, props);
    SDL_DestroyProperties(props);
    return true;
#endif
}

//=============================================================================================================

void SDLHost::finish_dialogs()
{
    std::vector<std::unique_ptr<PendingDialog>> finished;
    {
        const std::lock_guard<std::mutex> lock(m_dialogMutex);
        for (auto it = m_dialogs.begin(); it != m_dialogs.end();) {
            if ((*it)->finished) {
                finished.push_back(std::move(*it));
                it = m_dialogs.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (const std::unique_ptr<PendingDialog>& dialog : finished) {
        dialog->done(dialog->paths);
    }
}

//=============================================================================================================

void SDLHost::set_clipboard_text(const std::string& text)
{
    mne::viz::sdl::detail::set_sdl_clipboard_text(text);
}

//=============================================================================================================

std::string SDLHost::clipboard_text() const
{
    return mne::viz::sdl::detail::sdl_clipboard_text();
}

//=============================================================================================================

void SDLHost::set_text_input(bool active, const Rect& caret)
{
    if (m_main) {
        set_text_input_of(*m_main, active, caret);
    }
}

//=============================================================================================================

bool SDLHost::set_text_input_of(Output& output, bool active, const Rect& caret)
{
    return mne::viz::sdl::detail::set_sdl_text_input(output.window, active, caret);
}

//=============================================================================================================

bool SDLHost::dispatch(RenderSurfaceClient& mainClient)
{
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        const std::int64_t now = now_ms();
        // Events of other windows go to their clients
        const SDL_WindowID windowId = event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST ? event.window.windowID
            : (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP)              ? event.button.windowID
            : event.type == SDL_EVENT_MOUSE_MOTION                                                                ? event.motion.windowID
            : event.type == SDL_EVENT_MOUSE_WHEEL                                                                 ? event.wheel.windowID
            : (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP)                                ? event.key.windowID
            : event.type == SDL_EVENT_TEXT_INPUT                                                                  ? event.text.windowID
            : event.type == SDL_EVENT_TEXT_EDITING                                                                ? event.edit.windowID
                                                                                                                  : 0;
        ExtraWindow* extra = windowId != 0 && windowId != SDL_GetWindowID(m_native->window) ? extra_window(windowId) : nullptr;
        if (windowId != 0 && windowId != SDL_GetWindowID(m_native->window) && (!extra || !extra->client)) {
            continue;
        }
        RenderSurfaceClient& client = extra ? *extra->client : mainClient;
        if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
            if (!extra) {
                return false;
            }
            const int id = extra->id;
            extra->client->attach(nullptr);
            extra->client = nullptr;
            extra->closed = true;
            window_closed(id);
            continue;
        }
        if (extra && (event.type == SDL_EVENT_WINDOW_EXPOSED || event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED || event.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED)) {
            extra->update = true;
            continue;
        }
        switch (event.type) {
            case SDL_EVENT_QUIT:
                return false;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP: {
                m_altAlone = false;
                PointerEvent pointer;
                pointer.type = event.type == SDL_EVENT_MOUSE_BUTTON_UP ? PointerEvent::Type::Release
                    : event.button.clicks == 2                         ? PointerEvent::Type::DoubleClick
                                                                       : PointerEvent::Type::Press;
                pointer.x = event.button.x;
                pointer.y = event.button.y;
                pointer.button = button_of(event.button.button);
                pointer.buttons = buttons_of(SDL_GetMouseState(nullptr, nullptr));
                pointer.modifiers = modifiers_of(SDL_GetModState());
                pointer.timestamp_ms = now;
                client.handle_pointer(pointer);
                break;
            }
            case SDL_EVENT_MOUSE_MOTION: {
                PointerEvent pointer;
                pointer.x = event.motion.x;
                pointer.y = event.motion.y;
                pointer.buttons = buttons_of(event.motion.state);
                pointer.modifiers = modifiers_of(SDL_GetModState());
                pointer.timestamp_ms = now;
                client.handle_pointer(pointer);
                break;
            }
            case SDL_EVENT_MOUSE_WHEEL: {
                WheelEvent wheel;
                wheel.x = event.wheel.mouse_x;
                wheel.y = event.wheel.mouse_y;
                // SDL counts notches, mne_viz eighths of a degree (120 per notch)
                wheel.angle_delta_x = -120.0 * event.wheel.x;
                wheel.angle_delta_y = 120.0 * event.wheel.y;
                wheel.modifiers = modifiers_of(SDL_GetModState());
                wheel.timestamp_ms = now;
                client.handle_wheel(wheel);
                break;
            }
            case SDL_EVENT_KEY_UP:
                // Alt pressed and released alone is the menu bar's key on Windows and Linux (Key::Menu)
                if ((event.key.key == SDLK_LALT || event.key.key == SDLK_RALT) && m_altAlone && !extra && !m_menuBar) {
                    m_altAlone = false;
                    KeyEvent menu;
                    menu.key = Key::Menu;
                    menu.timestamp_ms = now;
                    if (!(m_keyHandler && m_keyHandler(menu))) {
                        client.handle_key(menu);
                    }
                }
                break;
            case SDL_EVENT_KEY_DOWN: {
                m_altAlone = (event.key.key == SDLK_LALT || event.key.key == SDLK_RALT) && !event.key.repeat;
                if (event.key.key == SDLK_LALT || event.key.key == SDLK_RALT || event.key.key == SDLK_LSHIFT || event.key.key == SDLK_RSHIFT ||
                    event.key.key == SDLK_LCTRL || event.key.key == SDLK_RCTRL || event.key.key == SDLK_LGUI || event.key.key == SDLK_RGUI) {
                    break;
                }
                const KeyEvent key = key_of(event.key, now);
                // Printable keys without shortcut modifiers come again as text input
                const bool shortcut = has_flag(key.modifiers, Modifier::Ctrl) || has_flag(key.modifiers, Modifier::Alt) ||
                    has_flag(key.modifiers, Modifier::Meta);
                SDL_Window* keyWindow = extra ? extra->output.window : m_native->window;
                if (key.key == Key::Character && !shortcut && SDL_TextInputActive(keyWindow)) {
                    break;
                }
                const bool used = (!extra && m_keyHandler && m_keyHandler(key)) || client.handle_key(key);
                if (!used && key.key == Key::Escape && !extra && !kBrowser) {
                    return false;
                }
                break;
            }
            case SDL_EVENT_TEXT_INPUT:
                for (const char32_t c : code_points_of(event.text.text)) {
                    KeyEvent key;
                    key.key = Key::Character;
                    key.character = c;
                    key.modifiers = modifiers_of(SDL_GetModState());
                    key.timestamp_ms = now;
                    if (!(!extra && m_keyHandler && m_keyHandler(key))) {
                        client.handle_key(key);
                    }
                }
                break;
            case SDL_EVENT_TEXT_EDITING: {
                // The composition of an input method; SDL counts its cursor in code points
                TextEditingEvent editing;
                editing.text = event.edit.text ? event.edit.text : "";
                editing.cursor = std::max(0, static_cast<int>(event.edit.start));
                editing.selection_length = std::max(0, static_cast<int>(event.edit.length));
                editing.cursor = std::min(editing.cursor, code_points_in(editing.text.c_str(), static_cast<int>(editing.text.size())));
                editing.timestamp_ms = now;
                client.handle_text_editing(editing);
                break;
            }
            case SDL_EVENT_WINDOW_EXPOSED:
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
                m_updateRequested = true;
                break;
            case SDL_EVENT_DROP_BEGIN:
                m_dropped.clear();
                break;
            case SDL_EVENT_DROP_FILE:
                // One event per file between the begin and the end of a drop; the path is UTF-8
                if (event.drop.data != nullptr && accepts_drops()) {
                    m_dropped.push_back(path_from_utf8(event.drop.data));
                }
                break;
            case SDL_EVENT_DROP_COMPLETE:
                files_dropped(std::exchange(m_dropped, {}));
                break;
            default:
                break;
        }
    }
    return true;
}

//=============================================================================================================

int SDLHost::open_window(RenderSurfaceClient& client, const std::string& title, int width, int height)
{
    // The browser has one canvas: an undocked tile stays in the window
    if (!is_open() || kBrowser) {
        return 0;
    }
    auto extra = std::make_unique<ExtraWindow>(*this, m_nextWindow);
    if (!open_output(extra->output, title, width, height)) {
        m_error = SDL_GetError();
        return 0;
    }
    SDL_StartTextInput(extra->output.window);
    extra->client = &client;
    client.attach(extra.get());
    m_extraWindows.push_back(std::move(extra));
    return m_nextWindow++;
}

//=============================================================================================================

void SDLHost::close_window(int id)
{
    for (const std::unique_ptr<ExtraWindow>& extra : m_extraWindows) {
        if (extra->id == id && extra->client) {
            extra->client->attach(nullptr);
            extra->client = nullptr;
            extra->closed = true;
        }
    }
}

//=============================================================================================================

std::vector<std::string> SDLHost::screens() const
{
    std::vector<std::string> names;
    if (!is_open()) {
        return names;
    }
    for (NamedDisplay& display : named_displays()) {
        names.push_back(std::move(display.name));
    }
    return names;
}

//=============================================================================================================

std::optional<WindowPlacement> SDLHost::window_placement(int id) const
{
    // Also a window closed in this event, which SDL destroys afterwards
    const auto extra = std::ranges::find_if(m_extraWindows, [id](const std::unique_ptr<ExtraWindow>& e) { return e->id == id; });
    if (extra == m_extraWindows.end() || (*extra)->output.window == nullptr) {
        return std::nullopt;
    }
    SDL_Window* window = (*extra)->output.window;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    if (!SDL_GetWindowPosition(window, &x, &y) || !SDL_GetWindowSize(window, &width, &height)) {
        return std::nullopt;
    }
    const SDL_DisplayID own = SDL_GetDisplayForWindow(window);
    for (const NamedDisplay& display : named_displays()) {
        if (display.id == own) {
            return WindowPlacement{display.name, x - display.bounds.x, y - display.bounds.y, width, height};
        }
    }
    return WindowPlacement{std::string(), x, y, width, height};
}

//=============================================================================================================

bool SDLHost::place_window(int id, const WindowPlacement& placement)
{
    const auto extra = std::ranges::find_if(m_extraWindows, [id](const std::unique_ptr<ExtraWindow>& e) { return e->id == id && !e->closed; });
    const std::vector<NamedDisplay> displays = named_displays();
    const auto display = std::ranges::find_if(displays, [&placement](const NamedDisplay& d) { return d.name == placement.screen; });
    if (extra == m_extraWindows.end() || display == displays.end() || placement.width <= 0 || placement.height <= 0) {
        return false;
    }
    // Inside the display's usable area, so a window of a larger display that is now smaller stays reachable
    SDL_Rect area = display->bounds;
    SDL_GetDisplayUsableBounds(display->id, &area);
    const int width = std::min(placement.width, area.w);
    const int height = std::min(placement.height, area.h);
    const int x = std::clamp(display->bounds.x + placement.x, area.x, area.x + area.w - width);
    const int y = std::clamp(display->bounds.y + placement.y, area.y, area.y + area.h - height);
    SDL_Window* window = (*extra)->output.window;
    return SDL_SetWindowSize(window, width, height) && SDL_SetWindowPosition(window, x, y);
}

//=============================================================================================================

void SDLHost::post(std::function<void()> task)
{
    const std::lock_guard<std::mutex> lock(m_postMutex);
    m_posted.push_back(std::move(task));
}

//=============================================================================================================

void SDLHost::run_posted()
{
    std::vector<std::function<void()>> tasks;
    {
        const std::lock_guard<std::mutex> lock(m_postMutex);
        tasks.swap(m_posted);
    }
    for (const std::function<void()>& task : tasks) {
        task();
    }
}

//=============================================================================================================

bool SDLHost::native_menus() const
{
    return m_menuBar != nullptr;
}

//=============================================================================================================

void SDLHost::set_menus(const std::vector<MenuItemDescription>& menus)
{
    if (!m_menuBar) {
        return;
    }
    const detail::MacMenuBar bar = detail::mac_menu_bar(menus, m_options.application.empty() ? m_options.title : m_options.application);
    if (m_menuBar->show(bar)) {
        for (const std::string& command : bar.conflicts) {
            mne::Log::warning("[SDLHost::set_menus] The shortcut of {} is reserved by macOS or taken by another entry; its menu entry shows none.", command);
        }
    }
}

//=============================================================================================================

void SDLHost::send_edit_key(char32_t key)
{
    // ⌘ and the key, to the window with the keys, as if typed: the drawn text fields cut, copy, paste and select
    KeyEvent event;
    event.key = Key::Character;
    event.character = key;
    event.modifiers = Modifier::Meta;
    event.timestamp_ms = now_ms();
    SDL_Window* focus = SDL_GetKeyboardFocus();
    if (focus != nullptr && focus != m_native->window) {
        if (ExtraWindow* extra = extra_window(SDL_GetWindowID(focus)); extra != nullptr && extra->client != nullptr) {
            extra->client->handle_key(event);
        }
        return;
    }
    if (m_running != nullptr && !(m_keyHandler && m_keyHandler(event))) {
        m_running->handle_key(event);
    }
}

//=============================================================================================================

int SDLHost::window_count() const
{
    int count = 0;
    for (const std::unique_ptr<ExtraWindow>& extra : m_extraWindows) {
        count += extra->closed ? 0 : 1;
    }
    return count;
}

//=============================================================================================================

SDLHost::ExtraWindow* SDLHost::extra_window(std::uint32_t sdl_id)
{
    for (const std::unique_ptr<ExtraWindow>& extra : m_extraWindows) {
        if (!extra->closed && SDL_GetWindowID(extra->output.window) == sdl_id) {
            return extra.get();
        }
    }
    return nullptr;
}

//=============================================================================================================

void SDLHost::update_extra_windows(std::int64_t now)
{
    for (std::size_t i = 0; i < m_extraWindows.size(); ++i) {
        ExtraWindow& extra = *m_extraWindows[i];
        if (extra.closed || !extra.client) {
            continue;
        }
        const RenderSurfaceSize size = size_of(extra.output.window);
        if (size.width != extra.size.width || size.height != extra.size.height || size.pixel_width != extra.size.pixel_width) {
            extra.size = size;
            extra.client->resize(size);
            extra.update = true;
        }
        if (extra.client->tick(now)) {
            extra.update = true;
        }
        if (extra.update) {
            extra.update = false;
            present(extra.output, *extra.client);
        }
    }
}

//=============================================================================================================

void SDLHost::remove_closed_windows()
{
    std::erase_if(m_extraWindows, [](const std::unique_ptr<ExtraWindow>& extra) {
        return extra->closed;
    });
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::unique_ptr<WorkbenchHost> mne::viz::sdl::make_workbench_host(const WorkbenchHostOptions& options)
{
    // The application's name, e.g. in the application menu of macOS ("About MNE-CPP", "Quit MNE-CPP")
    if (!options.application.empty()) {
        SDL_SetAppMetadata(options.application.c_str(), nullptr, nullptr);
    }
    SDLHost::Options sdl;
    sdl.title = options.title;
    sdl.application = options.application;
    sdl.width = options.width;
    sdl.height = options.height;
    return std::make_unique<SDLHost>(std::move(sdl));
}
