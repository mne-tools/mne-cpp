//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_window_host.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The MNE Scan window in a viz::WorkbenchHost: command line, backend choice and the host's hooks.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_window_host.h"

#include <mne/base/base.h>
#include <scan_client.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <format>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr const char* kProgram = "mne_scan";

/** The backends mne_scan knows, built or not. */
constexpr std::array<std::string_view, 2> kKnownBackends{"qt", "sdl"};

/** @return The names of @p backends, comma separated. */
std::string backend_names(std::span<const ScanWindowBackend> backends)
{
    std::string names;
    for (const ScanWindowBackend& backend : backends) {
        names += (names.empty() ? "" : ", ") + std::string(backend.name);
    }
    return names;
}

/** Shows the detached tiles of a workspace while it lives: disconnects them before the window goes. */
class DetachedTiles
{
public:
    DetachedTiles(WorkbenchHost& host, TileWorkspace& workspace, const TextMetrics& metrics)
    : m_host(host)
    {
        m_host.show_detached_tiles(&workspace, &metrics);
    }

    ~DetachedTiles()
    {
        m_host.show_detached_tiles(nullptr);
    }

    DetachedTiles(const DetachedTiles&) = delete;
    DetachedTiles& operator=(const DetachedTiles&) = delete;
    DetachedTiles(DetachedTiles&&) = delete;
    DetachedTiles& operator=(DetachedTiles&&) = delete;

private:
    WorkbenchHost& m_host;
};

} // namespace

//=============================================================================================================
// Command line
//=============================================================================================================

ScanWindowArguments mne::parse_scan_window_arguments(int argc, char* argv[])
{
    ScanWindowArguments arguments;
    arguments.options.control = true;
    const std::span<char*> args(argv, static_cast<std::size_t>(argc));
    const auto number = [](std::string_view text) {
        int result = -1;
        std::from_chars(text.data(), text.data() + text.size(), result);
        return result;
    };
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string_view arg(args[i]);
        const bool value = i + 1 < args.size();
        if (arg == "--help" || arg == "-h") {
            arguments.help = true;
        } else if (arg == "--backend" && value) {
            arguments.backend = args[++i];
        } else if (arg == "--dark") {
            arguments.options.dark = true;
        } else if (arg == "--attach") {
            arguments.options.service.start_service = false;
        } else if (arg == "--no-control") {
            arguments.options.control = false;
        } else if (arg == "--service" && value) {
            arguments.options.service.executable = args[++i];
        } else if (arg == "--stats") {
            arguments.stats = true;
        } else if (arg == "--frames" && value) {
            arguments.frames = number(args[++i]);
        } else if (arg == "--size" && value) {
            const std::string size(args[++i]);
            const std::size_t x = size.find('x');
            arguments.width = number(std::string_view(size).substr(0, x));
            arguments.height = x == std::string::npos ? 0 : number(std::string_view(size).substr(x + 1));
            if (arguments.width < 320 || arguments.height < 240) {
                arguments.error = "--size takes WIDTHxHEIGHT, at least 320x240";
            }
        } else if (!arg.empty() && arg.front() != '-' && arguments.options.project.empty()) {
            arguments.options.project = std::string(arg);
        } else {
            arguments.error = std::format("unknown option '{}'", arg);
        }
    }
    return arguments;
}

//=============================================================================================================

std::string mne::scan_window_usage(const std::string& program, std::span<const ScanWindowBackend> backends)
{
    const std::string built = backends.empty() ? std::string("none") : std::format("{}; default {}", backend_names(backends), backends.front().name);
    return std::format("{} [<project.mna>] [--backend qt|sdl] [--dark] [--service PATH] [--attach] [--no-control] [--size WxH] [--frames N] [--stats]\n"
                       "  The window of MNE Scan 3.0. It attaches to the running acquisition service or starts one\n"
                       "  ({} --headless --control); closing the window never stops a recording.\n"
                       "  <project.mna>   load this project's first setup once connected\n"
                       "  --backend NAME  the toolkit of the window, qt or sdl (built: {})\n"
                       "  --dark          Recording Dark instead of Clinic Light\n"
                       "  --service PATH  the mne_scan executable that runs the service\n"
                       "  --attach        attach to a running service only, start none\n"
                       "  --no-control    no control endpoint (ui.inspect, ui.screenshot, ui.invoke) for agents\n"
                       "  --size WxH      initial window size (1600x1000)\n"
                       "  --frames N      quit after N frames (tests)\n"
                       "  --stats         draw continuously and print the frame times when the window closes\n",
                       program,
                       program,
                       built);
}

//=============================================================================================================
// ScanFrameStatistics
//=============================================================================================================

void ScanFrameStatistics::add(double milliseconds, const ScanWindow& window)
{
    if (window.last_frame_unchanged()) {
        m_unchanged.push_back(milliseconds);
    } else if (window.step() == "record" && window.status()["state"].to_string() == "running") {
        m_live.push_back(milliseconds);
    } else {
        m_other.push_back(milliseconds);
    }
}

//=============================================================================================================

std::string ScanFrameStatistics::summary(const std::string& host) const
{
    const auto line = [](const char* name, std::vector<double> times) {
        if (times.empty()) {
            return std::format("  {:<26} no frames\n", name);
        }
        std::ranges::sort(times);
        const auto at = [&times](double fraction) {
            return times[std::min(times.size() - 1, static_cast<std::size_t>(fraction * static_cast<double>(times.size())))];
        };
        return std::format("  {:<26} {:6} frames  p50 {:7.2f} ms  p90 {:7.2f} ms  p99 {:7.2f} ms  max {:7.2f} ms\n",
                           name,
                           times.size(),
                           at(0.5),
                           at(0.9),
                           at(0.99),
                           times.back());
    };
    return std::format("MNE Scan frame times, {}:\n", host) + line("unchanged", m_unchanged) + line("live data (Record)", m_live) + line("other", m_other);
}

//=============================================================================================================
// The window in its host
//=============================================================================================================

int mne::run_scan_window(WorkbenchHost& host, ScanWindowArguments arguments)
{
    ScanWindow::Options& options = arguments.options;
    if (options.service.executable.empty()) {
        // This executable is the service too: mne_scan --headless --control
        options.service.executable = scan_service_executable();
    }
    options.drawn_menus = !host.native_menus();

    ScanWindow window(options);
    const FontTextMetrics metrics(FontLibrary::shared());
    const DetachedTiles detached(host, window.workspace(), metrics);
    host.set_menus(window.menus());
    host.set_command_handler([&window](const std::string& id) {
        window.trigger(id);
    });
    // Closing the window while the service records asks first; the window closes the host once the operator decided
    host.set_close_handler([&window]() {
        return window.request_close();
    });
    ScanWindow::HostHooks hooks;
    hooks.menus_changed = [&host, &window]() {
        host.set_menus(window.menus());
    };
    hooks.close = [&host]() {
        host.close();
    };
    window.set_host(hooks);
    window.start();

    int ticks = 0;
    std::int64_t counted = host.frame_count();
    ScanFrameStatistics statistics;
    host.run(window.root(), [&](std::int64_t now) {
        window.update(now);
        if (arguments.stats) {
            // Every frame is drawn, also unchanged ones; each counts by what it showed
            if (const std::int64_t drawn = host.frame_count(); drawn != counted && host.last_frame_ms() > 0.0) {
                counted = drawn;
                statistics.add(host.last_frame_ms(), window);
            }
            if (RenderSurface* surface = window.root().surface()) {
                surface->request_update();
            }
        }
        if (arguments.frames >= 0 && ++ticks >= arguments.frames) {
            host.close();
        }
    });
    window.set_host({});
    host.set_close_handler({});
    host.set_command_handler({});
    if (arguments.stats) {
        std::fputs(statistics.summary(std::format("{} host, {}", options.host, host.renderer_name())).c_str(), stdout);
    }
    return ScanExitSuccess;
}

//=============================================================================================================

int mne::run_scan_window(const ScanWindowArguments& arguments, std::span<const ScanWindowBackend> backends)
{
    if (arguments.help) {
        std::fputs(scan_window_usage(kProgram, backends).c_str(), stdout);
        return ScanExitSuccess;
    }
    std::string error = arguments.error;
    const std::string_view wanted = !arguments.backend.empty() ? std::string_view(arguments.backend) : (backends.empty() ? std::string_view() : backends.front().name);
    const auto backend = std::ranges::find(backends, wanted, &ScanWindowBackend::name);
    if (error.empty() && backends.empty()) {
        error = std::format("this {} is built without a window; run the acquisition service with {} --headless", kProgram, kProgram);
    } else if (error.empty() && std::ranges::find(kKnownBackends, wanted) == kKnownBackends.end()) {
        error = std::format("unknown backend '{}'; --backend takes qt or sdl", wanted);
    } else if (error.empty() && backend == backends.end()) {
        error = std::format("this {} is built without the {} backend; built: {}", kProgram, wanted, backend_names(backends));
    }
    if (!error.empty()) {
        std::fputs(std::format("{}: {}\n", kProgram, error).c_str(), stderr);
        std::fputs(scan_window_usage(kProgram, backends).c_str(), stderr);
        return ScanExitUsage;
    }

    WorkbenchHostOptions hostOptions;
    hostOptions.application = "MNE Scan";
    hostOptions.title = "MNE Scan";
    hostOptions.width = arguments.width;
    hostOptions.height = arguments.height;
    hostOptions.icon = resource_path("mne_scan/images/mne_scan_logo_128.png");
    const std::unique_ptr<WorkbenchHost> host = backend->make(hostOptions);
    if (!host || !host->is_open()) {
        std::fputs(std::format("{}: no window ({} backend): {}\n", kProgram, backend->name, host ? host->error() : std::string()).c_str(), stderr);
        return ScanExitFailure;
    }
    ScanWindowArguments chosen = arguments;
    chosen.options.host = std::string(backend->name);
    return run_scan_window(*host, std::move(chosen));
}
