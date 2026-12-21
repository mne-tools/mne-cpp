//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     window_runner.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The command line and the run loop of an application window (D43, D49): --backend qt|sdl, --size,
 *           --frames, --stats, --help, --dark, --control/--no-control and a project; the backends an executable is
 *           built with; the window in a viz::WorkbenchHost with its menus, detached tiles, close request and frame
 *           statistics.
 */

#ifndef VIZ_WINDOW_RUNNER_H
#define VIZ_WINDOW_RUNNER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/figures/theme.h>
#include <mne/viz/viz_global.h>
#include <mne/viz/workbench/workbench_host.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

class ApplicationWindow;

//=============================================================================================================
/**
 * Exit codes of an application's window, the same as those of MNE Scan.
 *
 * @since 3.0.0
 */
enum ApplicationExitCode : int
{
    ApplicationExitSuccess = 0, /**< The window closed, or the help was printed. */
    ApplicationExitFailure = 1, /**< The window could not be opened, or the application failed. */
    ApplicationExitUsage = 2,   /**< Wrong command line, e.g. an unknown option or a backend that is not built. */
    ApplicationExitControl = 3  /**< The control channel or its instance file cannot be opened. */
};

//=============================================================================================================
/**
 * @brief What an application tells the frame about itself: names, icon and the text of its usage.
 *
 * @snippet ex_viz_application/main.cpp application_usage
 *
 * @since 3.0.0
 */
struct ApplicationDescription
{
    std::string program{"mne_application"};     /**< The executable, e.g. "mne_scan". */
    std::string title{"MNE-CPP"};               /**< The name in titles, e.g. "MNE Scan". */
    std::string version{"3.0.0"};               /**< The version shown and written into instance files. */
    std::string summary{};                      /**< Lines below the synopsis, each starting with two spaces. */
    std::filesystem::path icon{};               /**< A PNG of the application's icon; empty for none. */
    std::span<const std::uint8_t> icon_png{};   /**< The icon as PNG bytes compiled into the program (mne_embed_resource()); wins over icon. @since 3.0.0 */
    std::string project_argument{"project"};    /**< Name of the positional argument, e.g. "project.mna". */
    std::string project_help{"open this file"}; /**< What the positional argument does. */
    std::string options_synopsis{};             /**< The application's own options in the synopsis, e.g. "[--attach]". */
    std::string options_help{};                 /**< Their help lines, each "  --option   what it does\n". */
    std::string without_window{};               /**< What to run in an executable built without a window backend; empty for nothing. */
    bool control_by_default = false;            /**< Whether the control endpoint opens unless --no-control (else with --control). */
    ThemeAccent accent = ThemeAccent::Blue;     /**< The accent of the window's Clinical Calm themes, the hue of the icon. @since 3.0.0 */
    std::string component{};                    /**< The component of MNE Launcher's catalog this application is, e.g. "mne_browse": Help › Help of the application (e.g. "MNE Browse Help") opens its manual (find_component_links() of mne_engine, where every link of MNE-CPP is kept); empty for none. @since 3.0.0 */
};

//=============================================================================================================
/**
 * @brief The command line of an application window.
 *
 * @snippet ex_viz_application/main.cpp window_usage
 *
 * @since 3.0.0
 */
struct WindowArguments
{
    std::string backend{}; /**< --backend: "qt" or "sdl"; empty for the first one built; the chosen one once running. */
    int width = 1600;      /**< --size: initial width. */
    int height = 1000;     /**< --size: initial height. */
    int frames = -1;       /**< --frames: frames to run before quitting, for tests; -1 until the window closes. */
    bool stats = false;    /**< --stats: draw continuously and print the frame times when the window closes. */
    bool help = false;     /**< --help was given. */
    bool dark = false;     /**< --dark: the dark theme. */
    bool control = false;  /**< The control endpoint (ui.*) with its instance file: --control, or by default without --no-control. */
    std::string project{}; /**< The positional argument; empty if none. */
    std::string error{};   /**< What is wrong with the command line; empty if nothing. */
};

//=============================================================================================================
/**
 * Reads an application-specific option of the window's command line.
 *
 * @param[in] option        The option, e.g. "--service".
 * @param[in] following     The arguments after it, for its value.
 *
 * @return How many arguments it took including the option (1 for a flag, 2 with a value); 0 for an option the
 *         application does not know.
 *
 * @since 3.0.0
 */
using WindowOptionHandler = std::function<std::size_t(std::string_view option, std::span<char* const> following)>;

//=============================================================================================================
/**
 * Reads the window's command line:
 *     [\<project\>] [--backend qt|sdl] [--dark] [--control|--no-control] [--size WxH] [--frames N] [--stats] [--help]
 * and the application's own options through @p handler.
 *
 * @param[in] argc          Argument count.
 * @param[in] argv          Arguments.
 * @param[in] description   The application; its control_by_default is the default of WindowArguments::control.
 * @param[in] handler       Reads the application's own options; empty for none.
 *
 * @return The arguments; WindowArguments::error says what is wrong.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT WindowArguments parse_window_arguments(int argc, char* argv[], const ApplicationDescription& description, const WindowOptionHandler& handler = {});

//=============================================================================================================
/**
 * @brief A window backend an executable is built with: its name and how it makes its host.
 *
 * @snippet ex_viz_application/main.cpp window_usage
 *
 * @since 3.0.0
 */
struct ApplicationBackend
{
    std::string_view name;                                               /**< "qt" or "sdl". */
    std::unique_ptr<WorkbenchHost> (*make)(const WorkbenchHostOptions&); /**< Makes the host. */
};

//=============================================================================================================
/**
 * @return The window backends of this executable, the default first (qt, then sdl). Not part of mne_viz: defined by
 *         the registration file that mne_add_application() (cmake/MneApplication.cmake) generates for the executable
 *         from the backends it is built with, so the choice needs no conditional code (D43).
 *
 * @since 3.0.0
 */
std::span<const ApplicationBackend> application_backends();

//=============================================================================================================
/**
 * @param[in] description   The application.
 * @param[in] backends      The backends it is built with; the first is the default.
 *
 * @return The window's usage text.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT std::string window_usage(const ApplicationDescription& description, std::span<const ApplicationBackend> backends);

//=============================================================================================================
/**
 * @brief Frame times of a window host (--stats), by the kinds of frames the window tells apart
 * (ApplicationWindow::frame_kinds()), e.g. unchanged frames, live data and the rest.
 *
 * @snippet ex_viz_application/main.cpp screenshot_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT FrameStatistics
{
public:
    //=========================================================================================================
    /**
     * @param[in] kinds     The kinds of frames in the order of the report.
     *
     * @since 3.0.0
     */
    explicit FrameStatistics(std::vector<std::string> kinds = {"unchanged", "other"});

    //=========================================================================================================
    /**
     * Counts a frame.
     *
     * @param[in] milliseconds  What the host spent on it.
     * @param[in] kind          Its kind; one not named before is reported after the others.
     *
     * @since 3.0.0
     */
    void add(double milliseconds, const std::string& kind);

    //=========================================================================================================
    /**
     * @param[in] kind  A kind of frame.
     *
     * @return The frames counted of that kind.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::size_t count(const std::string& kind) const;

    //=========================================================================================================
    /**
     * @param[in] application   The application, e.g. "MNE Scan".
     * @param[in] host          The host and its renderer, e.g. "sdl host, gpu metal/msl".
     *
     * @return "<application> frame times, <host>:" and the median and the 99th percentile of each kind, one line
     *         each.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::string summary(const std::string& application, const std::string& host) const;

private:
    std::vector<std::string> m_kinds;
    std::map<std::string, std::vector<double>, std::less<>> m_times;
};

//=============================================================================================================
/**
 * Runs an application window in @p host until it closes: wires the host's menus, command handler, detached tiles
 * and close request to the window, starts it, quits after --frames and prints the frame times for --stats.
 *
 * @param[in] host          The host.
 * @param[in] window        The window; it outlives the call.
 * @param[in] arguments     The command line; WindowArguments::backend names the host in the frame statistics.
 *
 * @return ApplicationExitSuccess.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT int run_application_window(WorkbenchHost& host, ApplicationWindow& window, const WindowArguments& arguments);

//=============================================================================================================
/**
 * Makes the window of an application in the host the frame chose.
 *
 * @param[in] host          The host of the chosen backend; it outlives the window.
 * @param[in] arguments     The command line; WindowArguments::backend is the chosen backend.
 *
 * @return The window; nullptr if it cannot be made.
 *
 * @since 3.0.0
 */
using ApplicationWindowFactory = std::function<std::unique_ptr<ApplicationWindow>(WorkbenchHost& host, const WindowArguments& arguments)>;

//=============================================================================================================
/**
 * Runs the window of an application: prints the usage for --help, reports a wrong command line or a backend that is
 * not built, makes the host of the chosen backend (the first one built without --backend), the window in it, and
 * runs it.
 *
 * @param[in] description   The application.
 * @param[in] arguments     The command line (parse_window_arguments()).
 * @param[in] backends      The backends the executable is built with (application_backends()).
 * @param[in] make_window   Makes the window in the host.
 *
 * @return ApplicationExitSuccess, ApplicationExitUsage for a wrong command line or ApplicationExitFailure if the window
 *         does not open.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT int run_application_window(const ApplicationDescription& description, const WindowArguments& arguments,
                                            std::span<const ApplicationBackend> backends, const ApplicationWindowFactory& make_window);

} // namespace mne::viz

#endif // VIZ_WINDOW_RUNNER_H
