//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_window_host.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The MNE Scan window in a viz::WorkbenchHost, once for every backend (D43): the command line of
 *           `mne_scan` without --headless, the choice of the backend (--backend qt|sdl), detached tiles, the close
 *           request while recording, --frames and --stats.
 */

#ifndef MNE_SCAN_WINDOW_HOST_H
#define MNE_SCAN_WINDOW_HOST_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_window.h"

#include <mne/viz/viz.h>
#include <scan_exit_code.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The command line of the MNE Scan window: `mne_scan` without --headless.
 *
 * @since 3.0.0
 */
struct ScanWindowArguments
{
    ScanWindow::Options options{}; /**< The window's options. */
    std::string backend{};         /**< --backend: "qt" or "sdl"; empty for the first one built. */
    int width = 1600;              /**< Initial width. */
    int height = 1000;             /**< Initial height. */
    int frames = -1;               /**< Frames to run before quitting, for tests; -1 until the window closes. */
    bool stats = false;            /**< --stats: draw continuously and print the frame times when the window closes. */
    bool help = false;             /**< --help was given. */
    std::string error{};           /**< What is wrong with the command line; empty if nothing. */
};

//=============================================================================================================
/**
 * @brief A backend the mne_scan executable is built with: its name and how it makes its host.
 *
 * @since 3.0.0
 */
struct ScanWindowBackend
{
    std::string_view name;                                                         /**< "qt" or "sdl". */
    std::unique_ptr<viz::WorkbenchHost> (*make)(const viz::WorkbenchHostOptions&); /**< Makes the host. */
};

//=============================================================================================================
/**
 * Reads the window's command line:
 *     [<project.mna>] [--backend qt|sdl] [--dark] [--service PATH] [--attach] [--no-control] [--size WxH]
 *     [--frames N] [--stats] [--help]
 *
 * @param[in] argc  Argument count.
 * @param[in] argv  Arguments.
 *
 * @return The arguments; ScanWindowArguments::error says what is wrong.
 *
 * @since 3.0.0
 */
ScanWindowArguments parse_scan_window_arguments(int argc, char* argv[]);

//=============================================================================================================
/**
 * @param[in] program   The executable's name.
 * @param[in] backends  The backends it is built with; the first is the default.
 *
 * @return The window's usage text.
 *
 * @since 3.0.0
 */
std::string scan_window_usage(const std::string& program, std::span<const ScanWindowBackend> backends);

//=============================================================================================================
/**
 * @brief Frame times of a window host (--stats), by what the frames showed: nothing new, live data of the Record
 * step, anything else.
 *
 * @since 3.0.0
 */
class ScanFrameStatistics
{
public:
    //=========================================================================================================
    /**
     * Counts a frame.
     *
     * @param[in] milliseconds  What the host spent on it.
     * @param[in] window        The window, for the step, the state of the acquisition and the frame's damage.
     *
     * @since 3.0.0
     */
    void add(double milliseconds, const ScanWindow& window);

    //=========================================================================================================
    /**
     * @param[in] host  The host and its renderer, e.g. "sdl host, gpu metal/msl".
     *
     * @return The median and the 99th percentile of each kind of frame, one line each.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::string summary(const std::string& host) const;

private:
    std::vector<double> m_unchanged;
    std::vector<double> m_live;
    std::vector<double> m_other;
};

//=============================================================================================================
/**
 * Runs the MNE Scan window in @p host until it closes: wires the host's menus, detached tiles and close request to
 * the window (closing while the service records asks first), starts the service if none runs (this executable with
 * --headless --control, unless --service names another), quits after --frames and prints the frame times for --stats.
 *
 * @param[in] host          The host; ScanWindowArguments::options.host names its backend for ui.inspect and --stats.
 * @param[in] arguments     The command line.
 *
 * @return ScanExitSuccess.
 *
 * @since 3.0.0
 */
int run_scan_window(viz::WorkbenchHost& host, ScanWindowArguments arguments);

//=============================================================================================================
/**
 * Runs `mne_scan` without --headless: prints the usage for --help, reports a wrong command line or a backend that
 * is not built, makes the host of the chosen backend (the first one built without --backend) and runs the window.
 *
 * @param[in] arguments     The command line (parse_scan_window_arguments()).
 * @param[in] backends      The backends the executable is built with.
 *
 * @return ScanExitSuccess, ScanExitUsage for a wrong command line or ScanExitFailure if the window does not open.
 *
 * @since 3.0.0
 */
int run_scan_window(const ScanWindowArguments& arguments, std::span<const ScanWindowBackend> backends);

} // namespace mne

#endif // MNE_SCAN_WINDOW_HOST_H
