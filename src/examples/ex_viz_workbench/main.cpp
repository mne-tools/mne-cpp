//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The workbench of the new MNE Scan, drawn by mne_viz alone: tiles, command palette, generated panels, in
 *           the Light and Dark themes.
 *
 * Without arguments the Record screen is drawn headless, its frame times are measured and the picture is published
 * through FigureWriter (MNE_CPP_FIGURE_DIR). --mockups DIR renders every screen in both themes at 1600 x 1000 with a
 * device pixel ratio of 2 into DIR. --backend sdl (or --window) shows a screen in SDL windows (--screen welcome|devices|
 * record|palette|mri|fnirs, --dark, --frames N); detaching a tile opens a second window and closing it docks the tile
 * again (--detach TILE detaches one at the start, e.g. --detach hpi). --backend qt (or --qt, --qt-host) runs the same
 * code in Qt windows with native menus: both hosts are a viz::WorkbenchHost, made by the examples' window library.
 * --data DIR names the MNE-sample-data directory (default resources/data/MNE-sample-data).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_scene_window.h"
#include "mockups.h"

#include <mne/base/base.h>
#include <mne/viz/viz.h>
#include <mne/viz/workbench/panel_dock.h>
#ifdef MNE_WORKBENCH_SDL
#include <mne/viz/backends/sdl/viz_sdl.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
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
using namespace workbench_example;

namespace
{

constexpr std::array kScreens = {Screen::Welcome, Screen::Devices, Screen::Record, Screen::Palette, Screen::MRI, Screen::FNIRS};

/** A surface without a window, for headless frames. */
class HeadlessSurface : public RenderSurface
{
public:
    void request_update() override
    {
    }

    std::int64_t now_ms() const override
    {
        return 0;
    }
};

double milliseconds_since(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

mne::RasterImage to_rgb(const Image& image)
{
    mne::RasterImage rgb(image.width, image.height);
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const Color c = image.pixel(x, y);
            rgb.set_pixel(x, y, {c.r, c.g, c.b});
        }
    }
    return rgb;
}

/** Draws a screen headless: the shell gets a size and font metrics, its frame goes through the software renderer. */
const Image& render(ScanScreen& screen, int width, int height, double ratio, SoftwareRenderer& renderer, const TextMetrics& metrics)
{
    //! [workbench_usage]
    WorkbenchShell& shell = screen.shell();
    shell.set_text_metrics(&metrics);
    RenderSurfaceSize size;
    size.width = width;
    size.height = height;
    size.pixel_width = static_cast<int>(width * ratio);
    size.pixel_height = static_cast<int>(height * ratio);
    size.device_pixel_ratio = ratio;
    shell.resize(size);
    GPUFrameTarget target;
    target.pixel_width = size.pixel_width;
    target.pixel_height = size.pixel_height;
    target.device_pixel_ratio = ratio;
    // Only the damage of the frame is drawn again into the image of the last one
    return renderer.redraw(shell.frame(target), shell.resources());
    //! [workbench_usage]
}

/** @return A menu entry that runs a command. */
MenuItemDescription entry_of(std::string id, std::string label, std::string shortcut)
{
    MenuItemDescription item;
    item.id = std::move(id);
    item.label = std::move(label);
    item.shortcut = std::move(shortcut);
    return item;
}

/** @return A top-level menu. */
MenuItemDescription menu_of(std::string label, std::vector<MenuItemDescription> children)
{
    MenuItemDescription item;
    item.label = std::move(label);
    item.children = std::move(children);
    return item;
}

/** Median and 99th percentile of frame times. */
struct FrameTimes
{
    double p50 = 0.0;
    double p99 = 0.0;
};

FrameTimes percentiles(std::vector<double> ms)
{
    if (ms.empty()) {
        return {};
    }
    std::sort(ms.begin(), ms.end());
    const auto at = [&ms](double q) {
        return ms[std::min(ms.size() - 1, static_cast<std::size_t>(std::llround(q * static_cast<double>(ms.size() - 1))))];
    };
    return FrameTimes{at(0.5), at(0.99)};
}

#ifdef MNE_WORKBENCH_SDL
/**
 * The same frame times with the SDL3 GPU API without a window (SDLOffscreenRenderer): every frame is recorded,
 * submitted and waited for. The first frames are compared with the software renderer.
 */
void bench_sdl_gpu(const std::filesystem::path& data, int frames)
{
    const FontTextMetrics metrics(FontLibrary::shared());
    for (const double ratio : {1.0, 2.0}) {
        //! [sdl_offscreen_renderer_usage]
        sdl::SDLOffscreenRenderer renderer;
        if (!renderer.is_available()) {
            std::printf("SDL GPU: no device (%s)\n", renderer.error().c_str());
            return;
        }
        renderer.set_fonts(FontLibrary::shared());
        std::unique_ptr<ScanScreen> screen = make_screen(Screen::Record, Theme::light(), data, true);
        HeadlessSurface surface;
        WorkbenchShell& shell = screen->shell();
        shell.attach(&surface);
        shell.set_text_metrics(&metrics);
        RenderSurfaceSize size;
        size.width = 1600;
        size.height = 1000;
        size.pixel_width = static_cast<int>(std::lround(1600 * ratio));
        size.pixel_height = static_cast<int>(std::lround(1000 * ratio));
        size.device_pixel_ratio = ratio;
        shell.resize(size);
        // The producer builds its frame for the SDL GPU API's clip space; only the damage is drawn again
        const GPUFrameTarget target = sdl::SDLOffscreenRenderer::frame_target(size.pixel_width, size.pixel_height, ratio);
        std::int64_t now = 0;
        const auto timed = [&](bool advance, bool whole) {
            const auto start = std::chrono::steady_clock::now();
            if (advance) {
                now += 16;
                screen->advance(now);
            }
            GPUFrame frame = shell.frame(target);
            if (whole) {
                frame.damage.reset();
            }
            renderer.render(frame, shell.resources());
            return milliseconds_since(start);
        };
        //! [sdl_offscreen_renderer_usage]
        screen->advance(now);
        const double first = timed(false, false);
        // The GPU image against the software renderer's
        SoftwareRenderer software;
        software.set_fonts(FontLibrary::shared());
        const GPUFrame frame = shell.frame(target); // before its resources: the order of arguments is unspecified
        const Image reference = software.render(frame, shell.resources());
        const Image gpu = renderer.download();
        int differing = 0;
        int largest = 0;
        for (std::size_t i = 0; i < gpu.rgba.size() && gpu.rgba.size() == reference.rgba.size(); i += 4) {
            int d = 0;
            for (std::size_t c = 0; c < 3; ++c) {
                d = std::max(d, std::abs(static_cast<int>(gpu.rgba[i + c]) - static_cast<int>(reference.rgba[i + c])));
            }
            largest = std::max(largest, d);
            differing += d > 16 ? 1 : 0;
        }
        std::vector<double> unchanged;
        std::vector<double> live;
        std::vector<double> full;
        unchanged.reserve(static_cast<std::size_t>(frames));
        live.reserve(static_cast<std::size_t>(frames));
        full.reserve(static_cast<std::size_t>(frames));
        for (int i = 0; i < frames; ++i) {
            unchanged.push_back(timed(false, false));
        }
        for (int i = 0; i < frames; ++i) {
            live.push_back(timed(true, false));
        }
        for (int i = 0; i < frames; ++i) {
            full.push_back(timed(false, true));
        }
        const FrameTimes u = percentiles(unchanged);
        const FrameTimes l = percentiles(live);
        const FrameTimes f = percentiles(full);
        std::printf("SDL GPU (%s) %.0fx: first %.1f ms | unchanged p50 %.2f p99 %.2f ms | live traces p50 %.2f p99 %.2f ms | full repaint p50 %.2f p99 %.2f ms | "
                    "vs software: %.3f %% of pixels differ by > 16, at most %d\n",
                    renderer.backend_name().c_str(), ratio, first, u.p50, u.p99, l.p50, l.p99, f.p50, f.p99,
                    gpu.rgba.empty() ? 100.0 : 100.0 * differing / (gpu.width * gpu.height), largest);
        shell.attach(nullptr);
    }
}
#endif

/**
 * Frame times of the Record screen with live raw data in the software renderer, at 1x and 2x: the first frame,
 * unchanged frames, frames in which only the live traces (and the recording clock) change, and full repaints
 * (frames without damage, layers cached).
 */
int run_bench(const std::filesystem::path& data, int frames)
{
    const FontTextMetrics metrics(FontLibrary::shared());
    for (const double ratio : {1.0, 2.0}) {
        std::unique_ptr<ScanScreen> screen = make_screen(Screen::Record, Theme::light(), data, true);
        HeadlessSurface surface;
        WorkbenchShell& shell = screen->shell();
        shell.attach(&surface);
        shell.set_text_metrics(&metrics);
        RenderSurfaceSize size;
        size.width = 1600;
        size.height = 1000;
        size.pixel_width = static_cast<int>(std::lround(1600 * ratio));
        size.pixel_height = static_cast<int>(std::lround(1000 * ratio));
        size.device_pixel_ratio = ratio;
        shell.resize(size);
        GPUFrameTarget target;
        target.pixel_width = size.pixel_width;
        target.pixel_height = size.pixel_height;
        target.device_pixel_ratio = ratio;
        SoftwareRenderer renderer;
        renderer.set_fonts(FontLibrary::shared());
        std::int64_t now = 0;
        const auto timed = [&](bool advance, bool whole) {
            const auto start = std::chrono::steady_clock::now();
            if (advance) {
                now += 16;
                screen->advance(now);
            }
            GPUFrame frame = shell.frame(target);
            if (whole) {
                frame.damage.reset();
            }
            renderer.redraw(frame, shell.resources());
            return milliseconds_since(start);
        };
        screen->advance(now);
        const double first = timed(false, false);
        std::vector<double> unchanged;
        std::vector<double> live;
        std::vector<double> full;
        unchanged.reserve(static_cast<std::size_t>(frames));
        live.reserve(static_cast<std::size_t>(frames));
        full.reserve(static_cast<std::size_t>(frames));
        for (int i = 0; i < frames; ++i) {
            unchanged.push_back(timed(false, false));
        }
        for (int i = 0; i < frames; ++i) {
            live.push_back(timed(true, false));
        }
        for (int i = 0; i < frames; ++i) {
            full.push_back(timed(false, true));
        }
        const FrameTimes u = percentiles(unchanged);
        const FrameTimes l = percentiles(live);
        const FrameTimes f = percentiles(full);
        std::printf("software %.0fx (%d x %d px): first %.1f ms | unchanged p50 %.2f p99 %.2f ms | live traces p50 %.2f p99 %.2f ms | full repaint p50 %.2f p99 %.2f ms\n",
                    ratio, size.pixel_width, size.pixel_height, first, u.p50, u.p99, l.p50, l.p99, f.p50, f.p99);
        shell.attach(nullptr);
    }
#ifdef MNE_WORKBENCH_SDL
    bench_sdl_gpu(data, frames);
#endif
    return 0;
}

int render_mockups(const std::filesystem::path& out, const std::filesystem::path& data)
{
    std::filesystem::create_directories(out);
    const FontTextMetrics metrics(FontLibrary::shared());
    int written = 0;
    for (const Theme& theme : {Theme::light(), Theme::dark()}) {
        for (const Screen s : kScreens) {
            const auto start = std::chrono::steady_clock::now();
            std::unique_ptr<ScanScreen> screen = make_screen(s, theme, data);
            // A renderer per client: its texture cache is keyed by the client's resource handles
            SoftwareRenderer renderer;
            renderer.set_fonts(FontLibrary::shared());
            const Image& image = render(*screen, 1600, 1000, 2.0, renderer, metrics);
            const std::filesystem::path file = out / ("scan_" + screen_name(s) + (theme.is_dark ? "_dark" : "_light") + ".png");
            if (to_rgb(image).save_png(file)) {
                ++written;
                std::printf("%s (%.0f ms)\n", file.string().c_str(), milliseconds_since(start));
            }
        }
    }
    return written == 2 * static_cast<int>(kScreens.size()) ? 0 : 1;
}

/** The Record screen headless, with frame times of a first frame, an unchanged frame and a frame after a hover. */
int run_headless(const std::filesystem::path& data)
{
    SoftwareRenderer renderer;
    renderer.set_fonts(FontLibrary::shared());
    const FontTextMetrics metrics(FontLibrary::shared());
    const Theme theme = Theme::light();
    std::unique_ptr<ScanScreen> screen = make_screen(Screen::Record, theme, data);
    HeadlessSurface surface;
    WorkbenchShell& shell = screen->shell();
    shell.attach(&surface);

    auto start = std::chrono::steady_clock::now();
    const Image first = render(*screen, 1600, 1000, 2.0, renderer, metrics);
    const double firstMs = milliseconds_since(start);
    start = std::chrono::steady_clock::now();
    render(*screen, 1600, 1000, 2.0, renderer, metrics);
    const double sameMs = milliseconds_since(start);
    // Hover the palette button: only the top bar is drawn again
    double hoverMs = 0.0;
    if (const std::optional<Rect> button = shell.region_rect("palette.open")) {
        PointerEvent move;
        move.x = button->center().x;
        move.y = button->center().y;
        shell.handle_pointer(move);
        start = std::chrono::steady_clock::now();
        render(*screen, 1600, 1000, 2.0, renderer, metrics);
        hoverMs = milliseconds_since(start);
    }
    std::printf("Record screen 1600 x 1000 at 2x: first frame %.1f ms, unchanged %.1f ms, after a hover %.1f ms\n", firstMs, sameMs, hoverMs);
    // The same at a device pixel ratio of 1, after the layers were made again for it
    render(*screen, 1600, 1000, 1.0, renderer, metrics);
    start = std::chrono::steady_clock::now();
    render(*screen, 1600, 1000, 1.0, renderer, metrics);
    std::printf("Record screen 1600 x 1000 at 1x: unchanged %.1f ms\n", milliseconds_since(start));
    //! [tile_layout_usage]
    // The arrangement of the tiles is saved with the session and restored from its JSON
    const std::string json = shell.workspace().layout().to_json();
    const std::optional<TileLayout> restored = TileLayout::from_json(json);
    //! [tile_layout_usage]
    if (!restored || restored->to_json() != json) {
        std::fprintf(stderr, "The layout did not survive its JSON\n");
        return 1;
    }
    //! [panel_dock_usage]
    // The dock of panels at the right is plain data: the files' tab moved into a group of its own between the step's
    // panel and the inspector, whose group shows its header alone; the window remembers it as JSON
    PanelDock dock;
    dock.set_default({DockGroup{.panels = {"step"}}, DockGroup{.panels = {"inspector"}}});
    dock.add("files", 0);
    dock.move("files", 1, -1, true);
    dock.set_collapsed(2, true);
    const std::vector<DockGroupSlot> slots = dock.arrange(Rect{0.0, 0.0, PanelDock::default_width, 800.0}, {});
    PanelDock remembered;
    remembered.set_default({DockGroup{.panels = {"step"}}, DockGroup{.panels = {"inspector"}}});
    //! [panel_dock_usage]
    if (slots.size() != 3 || !remembered.from_json(dock.to_json()) || remembered.groups() != dock.groups()) {
        std::fprintf(stderr, "The dock did not survive its JSON\n");
        return 1;
    }
    std::printf("Dock: %zu groups, the files' content %.0f px high\n", slots.size(), slots[1].content.height);
    FigureWriter::save(first, "workbench_record", "The Record screen of the new MNE Scan in Light, drawn by mne_viz's workbench.");
    shell.attach(nullptr);
    return first.width == 3200 && first.height == 2000 ? 0 : 1;
}

/** Shows a screen in a window of the backend (viz::WorkbenchHost); detached tiles get windows of their own. */
int show_screen(const std::string& backend, Screen which, bool dark, int frames, const std::filesystem::path& data, const std::string& detach)
{
    const std::unique_ptr<WorkbenchHost> host = make_window_host(backend, "MNE Scan", 1600, 1000);
    if (!host) {
        return frames < 0 ? 1 : 0; // no window here, e.g. without a display
    }
    // ex_viz_workbench --backend sdl ends with Escape when nothing else takes it
    return workbench_example::run_in_host(*host, which, dark, frames, data, detach);
}

Screen screen_from(std::string_view name)
{
    for (const Screen s : kScreens) {
        if (screen_name(s) == name) {
            return s;
        }
    }
    return Screen::Record;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

int workbench_example::run_in_host(WorkbenchHost& host, Screen which, bool dark, int frames, const std::filesystem::path& data, const std::string& detach)
{
    const Theme theme = dark ? Theme::dark() : Theme::light();
    std::unique_ptr<ScanScreen> screen = make_screen(which, theme, data, true);
    WorkbenchShell& shell = screen->shell();
    TileWorkspace& workspace = shell.workspace();
    std::printf("Window drawn by %s\n", host.renderer_name().c_str());
    const FontTextMetrics metrics(FontLibrary::shared());
    shell.set_text_metrics(&metrics);

    //! [workbench_host_usage]
    // The host - Qt or SDL - shows the tiles the workspace detaches in windows of their own and docks them again when
    // a window closes or its Dock button is pressed; the menus are native where the host has them
    host.show_detached_tiles(&workspace, &metrics);
    host.set_menus({menu_of("File", {entry_of("palette.open", "Command palette", "Ctrl+K")}), menu_of("View", {entry_of("view.inspector", "Inspector", "Ctrl+I")})});
    host.set_command_handler([&shell](const std::string& id) {
        shell.trigger(id);
    });
    //! [workbench_host_usage]
    //! [detached_tiles_usage]
    // A tile detached at the start gets its window at once
    if (!detach.empty() && (!workspace.detach(detach) || host.detached_tile_window(detach) == 0)) {
        std::fprintf(stderr, "Tile %s was not shown in a window of its own\n", detach.c_str());
        host.show_detached_tiles(nullptr);
        return 1;
    }
    //! [detached_tiles_usage]
    //! [window_placement_usage]
    // Where the window of the detached tile lies - its screen, its corner on the screen and its size - to open it there
    // again; WindowLayout keeps it per step with the layout
    if (const std::optional<WindowPlacement> placement = detach.empty() ? std::nullopt : host.tile_window_placement(detach)) {
        std::printf("Tile %s on screen '%s' at %d, %d, %d x %d\n", detach.c_str(), placement->screen.c_str(), placement->x, placement->y, placement->width, placement->height);
    }
    //! [window_placement_usage]
    WorkbenchShell::Callbacks commands;
    commands.command = [&](const std::string& command) {
        std::printf("command %s\n", command.c_str());
        if (command == "record.stop") {
            ConfirmationDialog dialog;
            dialog.id = "stop";
            dialog.title = "Stop the recording?";
            dialog.message = "The file is closed and the averages are kept. A new run starts a new file.";
            dialog.severity = StatusSeverity::Warning;
            dialog.confirm_label = "Stop recording";
            dialog.destructive = true;
            dialog.acknowledgement = "The stimulus presentation has ended";
            dialog.details = {InspectorRow{"File", "sub-07_run-02_meg.fif", StatusSeverity::Neutral, false, -1.0},
                              InspectorRow{"Duration", "00:12:34", StatusSeverity::Neutral, true, -1.0}};
            shell.show_dialog(dialog);
        } else if (command == "dialog.confirm.stop") {
            shell.set_recording(RecordingState::Idle);
        } else if (command.rfind("marker.add.", 0) == 0) {
            ToastMessage toast;
            toast.id = "marker";
            toast.title = "Event added";
            toast.message = "Marker " + command.substr(11) + " at the current time.";
            toast.severity = StatusSeverity::Positive;
            toast.duration_ms = 2500;
            shell.show_toast(toast);
        }
    };
    shell.set_callbacks(commands);
    std::vector<double> frameTimes;
    int ticks = 0;
    const int drawn = host.run(shell, [&](std::int64_t now) {
        if (host.last_frame_ms() > 0.0) {
            frameTimes.push_back(host.last_frame_ms());
        }
        screen->advance(now);
        if (frames > 0 && ++ticks >= frames) {
            host.close();
        }
    });
    host.show_detached_tiles(nullptr);
    const FrameTimes times = percentiles(frameTimes);
    std::printf("%d frames, p50 %.2f ms, p99 %.2f ms per frame\n", drawn, times.p50, times.p99);
    return drawn >= 0 ? 0 : 1;
}

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    std::filesystem::path data = std::filesystem::path(MNE_SOURCE_DIR) / "resources" / "data" / "MNE-sample-data";
    std::filesystem::path mockups;
    std::string backend; // the window host, qt or sdl; none draws headless
    bool dark = false;
    int frames = -1;
    bool bench = false;
    std::string detach;
    Screen screen = Screen::Record;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const bool hasValue = i + 1 < argc;
        if (arg == "--mockups" && hasValue) {
            mockups = argv[++i];
        } else if (arg == "--data" && hasValue) {
            data = argv[++i];
        } else if (arg == "--backend" && hasValue) {
            backend = argv[++i];
        } else if (arg == "--qt" || arg == "--qt-host") {
            backend = "qt";
        } else if (arg == "--window") {
            backend = "sdl";
        } else if (arg == "--bench") {
            bench = true;
        } else if (arg == "--dark") {
            dark = true;
        } else if (arg == "--frames" && hasValue) {
            const std::string_view value = argv[++i];
            if (std::from_chars(value.data(), value.data() + value.size(), frames).ec != std::errc{}) {
                frames = -1;
            }
        } else if (arg == "--detach" && hasValue) {
            detach = argv[++i];
        } else if (arg == "--screen" && hasValue) {
            screen = screen_from(argv[++i]);
        }
    }
    if (!mockups.empty()) {
        return render_mockups(mockups, data);
    }
    if (bench) {
        return run_bench(data, frames > 0 ? frames : 120);
    }
    if (!backend.empty()) {
        return show_screen(backend, screen, dark, frames, data, detach);
    }
    return run_headless(data);
}
