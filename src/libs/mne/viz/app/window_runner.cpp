//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     window_runner.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The command line, the backend choice and the run loop of an application window.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "window_runner.h"

#include "application_window.h"

#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/workbench/window_layout.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** The backends the frame knows, built or not. */
constexpr std::array<std::string_view, 2> kKnownBackends{"qt", "sdl"};

/** @return The names of @p backends, comma separated. */
std::string backend_names(std::span<const ApplicationBackend> backends)
{
    std::string names;
    for (const ApplicationBackend& backend : backends) {
        names += (names.empty() ? "" : ", ") + std::string(backend.name);
    }
    return names;
}

/** Shows the undocked tiles of a window in windows of the host while it runs: remembers and closes them before the window goes. */
class UndockedTiles
{
public:
    UndockedTiles(WorkbenchHost& host, WindowLayout& layout, const TextMetrics& metrics)
    : m_layout(layout)
    {
        m_layout.set_host(&host, &metrics);
    }

    ~UndockedTiles()
    {
        m_layout.set_host(nullptr);
    }

    UndockedTiles(const UndockedTiles&) = delete;
    UndockedTiles& operator=(const UndockedTiles&) = delete;
    UndockedTiles(UndockedTiles&&) = delete;
    UndockedTiles& operator=(UndockedTiles&&) = delete;

private:
    WindowLayout& m_layout;
};

} // namespace

//=============================================================================================================
// Command line
//=============================================================================================================

WindowArguments mne::viz::parse_window_arguments(int argc, char* argv[], const ApplicationDescription& description, const WindowOptionHandler& handler)
{
    WindowArguments arguments;
    arguments.control = description.control_by_default;
    const std::span<char* const> args(argv, static_cast<std::size_t>(argc));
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
            arguments.dark = true;
        } else if (arg == "--control") {
            arguments.control = true;
        } else if (arg == "--no-control") {
            arguments.control = false;
        } else if (arg == "--stats") {
            arguments.stats = true;
        } else if (arg == "--frames" && value) {
            arguments.frames = number(args[++i]);
        } else if (arg == "--size" && value) {
            const std::string_view size(args[++i]);
            const std::size_t x = size.find('x');
            arguments.width = number(size.substr(0, x));
            arguments.height = x == std::string_view::npos ? 0 : number(size.substr(x + 1));
            if (arguments.width < 320 || arguments.height < 240) {
                arguments.error = "--size takes WIDTHxHEIGHT, at least 320x240";
            }
        } else if (const std::size_t taken = handler ? handler(arg, args.subspan(i + 1)) : 0; taken > 0) {
            i += taken - 1;
        } else if (!arg.empty() && arg.front() != '-' && arguments.project.empty()) {
            arguments.project = std::string(arg);
        } else {
            arguments.error = std::format("unknown option '{}'", arg);
        }
    }
    return arguments;
}

//=============================================================================================================

std::string mne::viz::window_usage(const ApplicationDescription& description, std::span<const ApplicationBackend> backends)
{
    const std::string built = backends.empty() ? std::string("none") : std::format("{}; default {}", backend_names(backends), backends.front().name);
    const std::string synopsis = description.options_synopsis.empty() ? std::string() : " " + description.options_synopsis;
    const std::string control = description.control_by_default ? "[--no-control]" : "[--control]";
    const std::string controlHelp = description.control_by_default ? "  --no-control    no control endpoint (ui.inspect, ui.screenshot, ui.invoke) for agents\n"
                                                                   : "  --control       open the control endpoint (ui.inspect, ui.screenshot, ui.invoke) for scripts and agents\n";
    return std::format("{} [<{}>] [--backend qt|sdl] [--dark]{} {} [--size WxH] [--frames N] [--stats]\n"
                       "{}"
                       "  {:<15} {}\n"
                       "  --backend NAME  the toolkit of the window, qt or sdl (built: {})\n"
                       "  --dark          {} instead of {}\n"
                       "{}"
                       "{}"
                       "  --size WxH      initial window size (1600x1000)\n"
                       "  --frames N      quit after N frames (tests)\n"
                       "  --stats         draw continuously and print the frame times when the window closes\n",
                       description.program,
                       description.project_argument,
                       synopsis,
                       control,
                       description.summary,
                       "<" + description.project_argument + ">",
                       description.project_help,
                       built,
                       Theme::dark(description.accent).name,
                       Theme::light(description.accent).name,
                       description.options_help,
                       controlHelp);
}

//=============================================================================================================
// FrameStatistics
//=============================================================================================================

FrameStatistics::FrameStatistics(std::vector<std::string> kinds)
: m_kinds(std::move(kinds))
{
}

//=============================================================================================================

void FrameStatistics::add(double milliseconds, const std::string& kind)
{
    if (std::ranges::find(m_kinds, kind) == m_kinds.end()) {
        m_kinds.push_back(kind);
    }
    m_times[kind].push_back(milliseconds);
}

//=============================================================================================================

std::size_t FrameStatistics::count(const std::string& kind) const
{
    const auto it = m_times.find(kind);
    return it == m_times.end() ? 0 : it->second.size();
}

//=============================================================================================================

std::string FrameStatistics::summary(const std::string& application, const std::string& host) const
{
    const auto line = [](const std::string& name, std::vector<double> times) {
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
    std::string text = std::format("{} frame times, {}:\n", application, host);
    for (const std::string& kind : m_kinds) {
        const auto it = m_times.find(kind);
        text += line(kind, it == m_times.end() ? std::vector<double>() : it->second);
    }
    return text;
}

//=============================================================================================================
// The window in its host
//=============================================================================================================

int mne::viz::run_application_window(WorkbenchHost& host, ApplicationWindow& window, const WindowArguments& arguments)
{
    const FontTextMetrics metrics(FontLibrary::shared());
    host.set_menus(window.menus());
    host.set_command_handler([&window](const std::string& id) {
        window.trigger(id);
    });
    // The window may ask first (e.g. while recording) and closes the host once the user decided
    host.set_close_handler([&window]() {
        return window.request_close();
    });
    ApplicationHostHooks hooks;
    hooks.menus_changed = [&host, &window]() {
        host.set_menus(window.menus());
    };
    hooks.close = [&host]() {
        host.close();
    };
    window.set_host(hooks);
    // Files dropped on the main window open in the application, if it takes them
    if (window.accepts_drops()) {
        host.set_drop_handler([&window](const std::vector<std::filesystem::path>& files) { window.drop_files(files); });
    }
    window.start();
    // After start: the windows the current step remembers open on the screens that are still connected
    const UndockedTiles undocked(host, window.window_layout(), metrics);

    int ticks = 0;
    std::int64_t counted = host.frame_count();
    FrameStatistics statistics(window.frame_kinds());
    host.run(window.root(), [&](std::int64_t now) {
        window.update(now);
        if (arguments.stats) {
            // Every frame is drawn, also unchanged ones; each counts by what it showed
            if (const std::int64_t drawn = host.frame_count(); drawn != counted && host.last_frame_ms() > 0.0) {
                counted = drawn;
                statistics.add(host.last_frame_ms(), window.frame_kind());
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
    host.set_drop_handler({});
    host.set_close_handler({});
    host.set_command_handler({});
    if (arguments.stats) {
        std::fputs(statistics.summary(window.title(), std::format("{} host, {}", arguments.backend, host.renderer_name())).c_str(), stdout);
    }
    return ApplicationExitSuccess;
}

//=============================================================================================================

int mne::viz::run_application_window(const ApplicationDescription& description, const WindowArguments& arguments, std::span<const ApplicationBackend> backends,
                                     const ApplicationWindowFactory& make_window)
{
    const std::string& program = description.program;
    if (arguments.help) {
        std::fputs(window_usage(description, backends).c_str(), stdout);
        return ApplicationExitSuccess;
    }
    std::string error = arguments.error;
    const std::string_view wanted = !arguments.backend.empty() ? std::string_view(arguments.backend) : (backends.empty() ? std::string_view() : backends.front().name);
    const auto backend = std::ranges::find(backends, wanted, &ApplicationBackend::name);
    if (error.empty() && backends.empty()) {
        error = std::format("this {} is built without a window", program);
        if (!description.without_window.empty()) {
            error += "; " + description.without_window;
        }
    } else if (error.empty() && std::ranges::find(kKnownBackends, wanted) == kKnownBackends.end()) {
        error = std::format("unknown backend '{}'; --backend takes qt or sdl", wanted);
    } else if (error.empty() && backend == backends.end()) {
        error = std::format("this {} is built without the {} backend; built: {}", program, wanted, backend_names(backends));
    }
    if (!error.empty()) {
        std::fputs(std::format("{}: {}\n", program, error).c_str(), stderr);
        std::fputs(window_usage(description, backends).c_str(), stderr);
        return ApplicationExitUsage;
    }

    WorkbenchHostOptions hostOptions;
    hostOptions.application = description.title;
    hostOptions.title = description.title;
    hostOptions.width = arguments.width;
    hostOptions.height = arguments.height;
    hostOptions.icon = description.icon;
    const std::unique_ptr<WorkbenchHost> host = backend->make(hostOptions);
    if (!host || !host->is_open()) {
        std::fputs(std::format("{}: no window ({} backend): {}\n", program, backend->name, host ? host->error() : std::string()).c_str(), stderr);
        return ApplicationExitFailure;
    }
    WindowArguments chosen = arguments;
    chosen.backend = std::string(backend->name);
    const std::unique_ptr<ApplicationWindow> window = make_window ? make_window(*host, chosen) : nullptr;
    if (!window) {
        std::fputs(std::format("{}: no window ({} backend)\n", program, backend->name).c_str(), stderr);
        return ApplicationExitFailure;
    }
    return run_application_window(*host, *window, chosen);
}
