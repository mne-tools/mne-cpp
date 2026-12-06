//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mockups.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The screens of the new MNE Scan built from the workbench of mne_viz, for headless mockups and the SDL
 *           window of ex_viz_workbench.
 */

#ifndef EX_VIZ_WORKBENCH_MOCKUPS_H
#define EX_VIZ_WORKBENCH_MOCKUPS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace workbench_example
{

//=============================================================================================================
/**
 * The screens that can be built.
 */
enum class Screen
{
    Welcome, /**< Welcome screen with recent setups and presets. */
    Devices, /**< Devices step: presets and a generated amplifier panel. */
    Record,  /**< Record step of MEG/EEG: raw data, evoked responses, topography, head position. */
    Palette, /**< The Record step with the command palette open. */
    MRI,     /**< MRI layout: k-space, reconstructed frame, EEG and the closed loop. */
    FNIRS    /**< fNIRS layout: optodes with signal quality and haemoglobin traces. */
};

//=============================================================================================================
/**
 * @param[in] screen    A screen.
 *
 * @return Its name in file names, e.g. "record".
 */
std::string screen_name(Screen screen);

//=============================================================================================================
/**
 * A screen with everything it shows: the shell, its workspace and the child views. Built anew for each theme.
 */
class ScanScreen
{
public:
    virtual ~ScanScreen() = default;

    //=========================================================================================================
    /**
     * @return The shell, the client a host shows.
     */
    virtual mne::viz::WorkbenchShell& shell() = 0;

    //=========================================================================================================
    /**
     * Advances the simulated session, e.g. the recording clock, for interactive runs.
     *
     * @param[in] now_ms    The host's clock.
     */
    virtual void advance(std::int64_t now_ms) = 0;
};

//=============================================================================================================
/**
 * Builds a screen.
 *
 * @param[in] screen    Which screen.
 * @param[in] theme     Its theme.
 * @param[in] data_dir  Directory of MNE-sample-data; synthetic data is used where files are missing.
 * @param[in] live      Whether the raw data of the Record screen stream into a trace view as ScanScreen::advance()
 *                      goes on, rather than being painted once for the mockups.
 *
 * @return The screen.
 */
std::unique_ptr<ScanScreen> make_screen(Screen screen, const mne::viz::Theme& theme, const std::filesystem::path& data_dir, bool live = false);

//=============================================================================================================
/**
 * Shows a screen in a host of any backend (Qt or SDL) until it closes: menus, detached tiles, the frame clock.
 *
 * @param[in] host      The host.
 * @param[in] which     Screen to show.
 * @param[in] dark      Recording Dark instead of Clinic Light.
 * @param[in] frames    Frames after which the window closes; 0 or less keeps it open until it is closed.
 * @param[in] data      MNE-sample-data directory.
 * @param[in] detach    A tile to detach at the start; empty for none.
 *
 * @return 0, or 1 if the tile was not shown in a window of its own.
 */
int run_in_host(mne::viz::WorkbenchHost& host, Screen which, bool dark, int frames, const std::filesystem::path& data, const std::string& detach);

} // namespace workbench_example

#endif // EX_VIZ_WORKBENCH_MOCKUPS_H
