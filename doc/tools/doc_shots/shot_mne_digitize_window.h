//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     shot_mne_digitize_window.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 *
 * @brief    Renderer for the `mne_digitize_window` shot kind.
 */

#ifndef DOCSHOTS_SHOT_MNE_DIGITIZE_WINDOW_H
#define DOCSHOTS_SHOT_MNE_DIGITIZE_WINDOW_H

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QString>

namespace DOCSHOTS
{

struct ShotSpec;

//=============================================================================================================
/**
 * Make the MNE Digitize window without a host, with private settings, run the commands of the setup as a user or an
 * agent would, and draw the window or one of its tiles offscreen through mne_viz's software renderer.
 *
 * Setup keys: `dark` (bool; Dark instead of Light), `tile` (a tile id; the whole window without
 * it) and `actions`, run in order, each one of
 *     {"run": "<command>", "params": {...}}  a registry command, e.g. "digitize.connect" or "digitize.take"; a "file",
 *                                            "head", "surface", "trans" or "root" in "{tmp}/" goes to a temporary
 *                                            folder of the shot, another relative one is resolved against the
 *                                            repository;
 *     {"chrome": "<command>"}                a command of the window's chrome, e.g. "rail.order" or
 *                                            "point.select.Nasion" (a point of the list clicked);
 *     {"trigger": "<command>"}               a control of the frame as a click on it, e.g. "arrange.open";
 *     {"wait_s": <seconds>}                  let the window run.
 * A failing command fails the shot.
 *
 * @param[in] spec       Shot specification.
 * @param[in] outPath    Destination PNG.
 * @param[out] skipped   Whether a file of the setup is missing (the MNE sample data), so the shot is skipped.
 * @param[out] err       Diagnostics on failure.
 * @return               True if the PNG was written.
 */
bool renderMneDigitizeWindow(const ShotSpec& spec, const QString& outPath, bool& skipped, QString& err);

} // namespace DOCSHOTS

#endif // DOCSHOTS_SHOT_MNE_DIGITIZE_WINDOW_H
