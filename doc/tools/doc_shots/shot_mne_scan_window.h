//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     shot_mne_scan_window.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 *
 * @brief    Renderer for the `mne_scan_window` shot kind.
 */

#ifndef DOCSHOTS_SHOT_MNE_SCAN_WINDOW_H
#define DOCSHOTS_SHOT_MNE_SCAN_WINDOW_H

#include <QString>

namespace DOCSHOTS
{

struct ShotSpec;

//=============================================================================================================
/**
 * Start the MNE Scan acquisition service (mne_scan --headless) with private settings, attach the MNE Scan window
 * to it without a host, run the window commands of the setup as a user would, and draw the window offscreen
 * through mne_viz's software renderer. The service is asked to quit afterwards.
 *
 * Setup keys: `dark` (bool; Recording Dark instead of Clinic Light) and `actions`, run in order, each one of
 *     {"trigger": "<command>"}               a window, palette or service command, e.g. "example.scan_mri";
 *     {"wait_s": <seconds>}                  let the window and the service run;
 *     {"wait_for": {...}, "timeout_s": <s>}  wait until every given fact holds: "step", "modality", "state"
 *                                            (of the service, e.g. "running"), "tiles" (ids that show a view),
 *                                            "view" with "key" and "above" (a number in the view's ui.inspect);
 *                                            a timeout fails the shot.
 * The toasts are dismissed before the capture, so the window shows alone.
 *
 * @param[in] spec       Shot specification.
 * @param[in] outPath    Destination PNG.
 * @param[out] skipped   Always false.
 * @param[out] err       Diagnostics on failure.
 * @return               True if the PNG was written.
 */
bool renderMneScanWindow(const ShotSpec& spec, const QString& outPath, bool& skipped, QString& err);

} // namespace DOCSHOTS

#endif // DOCSHOTS_SHOT_MNE_SCAN_WINDOW_H
