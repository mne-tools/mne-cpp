//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     shot_mne_analyze_window.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 *
 * @brief    Renderer for the `mne_analyze_window` shot kind: the MNE Analyze window driven by its own commands and
 *           drawn offscreen.
 */

#ifndef DOCSHOTS_SHOT_MNE_ANALYZE_WINDOW_H
#define DOCSHOTS_SHOT_MNE_ANALYZE_WINDOW_H

#include <analyze_session.h>
#include <analyze_window.h>

#include <mne/viz/viz.h>

#include <QString>

#include <functional>
#include <memory>

namespace DOCSHOTS
{

struct ShotSpec;

//=============================================================================================================
/**
 * Make the MNE Analyze window without a host, with private settings and the MNE sample data, run the commands of
 * the setup as a user or an agent would, and draw the window or one of its tiles offscreen through mne_viz's
 * software renderer.
 *
 * Setup keys: `dark` (bool; Dark instead of Light), `tile` (a tile id; the whole window without it)
 * and `actions`, run in order, each one of
 *     {"run": "<command>", "params": {...}}  a registry command, e.g. "analyze.sample.open" or "analyze.view.surface"
 *                                            (a "file" in "{tmp}/" goes to a temporary folder of the shot,
 *                                            another relative one is resolved against the repository);
 *     {"chrome": "<command>"}                a command of the window's chrome, e.g. "rail.cookbook" or "step.anatomy";
 *     {"trigger": "<command>"}               a control of the frame as a click on it, e.g. "arrange.open" (the layout
 *                                            popover) or "arrange.tile.raw";
 *     {"wait_s": <seconds>}                  let the window run;
 *     {"wait_for": "estimate"}               wait until the source estimate is on the cortex (60 s at most).
 * A failing command fails the shot.
 *
 * @param[in] spec       Shot specification.
 * @param[in] outPath    Destination PNG.
 * @param[out] skipped   Always false.
 * @param[out] err       Diagnostics on failure.
 * @return               True if the PNG was written.
 */
bool renderMneAnalyzeWindow(const ShotSpec& spec, const QString& outPath, bool& skipped, QString& err);

//=============================================================================================================
/**
 * @brief An application on MNE Analyze's core and views, as a shot draws it: MNE Analyze, or MNE Inspect.
 */
struct AnalyzeWindowShotProfile
{
    mne::viz::ApplicationDescription description;  /**< The application. */
    mne::AnalyzeWindowProfile window;               /**< What its window shows. */
    /** Registers the profile's own commands and its admission before MNE Analyze's commands register; what it returns
     *  lives as long as the application. Empty for none. */
    std::function<std::shared_ptr<void>(mne::viz::Application& application, mne::AnalyzeSession& session)> setup;
    /** Adds to the window, e.g. MNE Inspect's library: called with the frame, the application, what setup returned and
     *  the window's profile (to set its extension) before the window is made; what it returns outlives the window and
     *  the frame. Empty for none. */
    std::function<std::shared_ptr<void>(mne::viz::ApplicationFrame& frame, mne::viz::Application& application, const std::shared_ptr<void>& setup, mne::AnalyzeWindowProfile& window)> extend;
};

//=============================================================================================================
/**
 * Draws the window of an application on MNE Analyze's core and views as renderMneAnalyzeWindow() does, with the
 * setup key `actions` taking also {"drop": ["<file>", ...]}: files dropped on the window (relative ones against the
 * repository), and {"tool": "<program>", "args": [...]}: a command-line tool of MNE-CPP beside the shots' program,
 * e.g. mne_raw_to_bids writing a BIDS dataset into "{tmp}/..." (arguments in "{tmp}/" go to the shot's temporary
 * folder, those in "resources/" are resolved against the repository).
 *
 * @param[in] spec       Shot specification.
 * @param[in] outPath    Destination PNG.
 * @param[out] skipped   Always false.
 * @param[out] err       Diagnostics on failure.
 * @param[in] profile    The application.
 * @return               True if the PNG was written.
 */
bool renderAnalyzeProfileWindow(const ShotSpec& spec, const QString& outPath, bool& skipped, QString& err, const AnalyzeWindowShotProfile& profile);

} // namespace DOCSHOTS

#endif // DOCSHOTS_SHOT_MNE_ANALYZE_WINDOW_H
