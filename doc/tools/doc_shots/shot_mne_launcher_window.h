//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     shot_mne_launcher_window.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 *
 * @brief    Renderer for the `mne_launcher_window` shot kind.
 */

#ifndef DOCSHOTS_SHOT_MNE_LAUNCHER_WINDOW_H
#define DOCSHOTS_SHOT_MNE_LAUNCHER_WINDOW_H

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QString>

namespace DOCSHOTS
{

struct ShotSpec;

//=============================================================================================================
/**
 * Make MNE Launcher's window without a host on a local catalog (scripts/release/make_manifest.py demo: every component
 * with its real name and description in the channels stable, beta and nightly, signed with a throwaway key; no
 * network), with private settings and folders, run the commands of the setup as a person or an agent would, and draw
 * the window offscreen through mne_viz's software renderer.
 *
 * Setup keys: `dark` (bool), `installable` (the components with archives, default
 * "runtime,launcher,mne_analyze,mne_browse,mne_inspect,tools"), `clients` (MCP clients made to look installed, e.g.
 * ["claude-desktop", "vscode"]) and `actions`, run in order, each one of
 *     {"run": "<command>", "params": {...}}   a registry command; a job is waited for;
 *     {"start": "<command>", "params": {...}} a job, not waited for;
 *     {"stall": "<component>", "fraction": f} its download stops at f until the shot is taken (an update in progress);
 *     {"agents": true}                         the person lets AI agents use MNE-CPP apps;
 *     {"add_to": "<client>"}                   the person adds MNE-CPP to an MCP client;
 *     {"chrome": "<command>"}                  a command of the window's chrome, e.g. "rail.settings";
 *     {"menu": "<component>"}                  the "..." menu of a component opened;
 *     {"wait_s": <seconds>}                    let the window run.
 * A failing command fails the shot.
 *
 * @param[in] spec       Shot specification.
 * @param[in] outPath    Destination PNG.
 * @param[out] skipped   Whether Python 3 is missing, so the shot is skipped.
 * @param[out] err       Diagnostics on failure.
 * @return               True if the PNG was written.
 */
bool renderMneLauncherWindow(const ShotSpec& spec, const QString& outPath, bool& skipped, QString& err);

} // namespace DOCSHOTS

#endif // DOCSHOTS_SHOT_MNE_LAUNCHER_WINDOW_H
