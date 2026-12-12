//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     shot_mne_inspect_window.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 *
 * @brief    Renderer for the `mne_inspect_window` shot kind: the MNE Inspect window, MNE Analyze's core and views with
 *           the profile of the quick viewer, driven by its commands and drawn offscreen.
 */

#ifndef DOCSHOTS_SHOT_MNE_INSPECT_WINDOW_H
#define DOCSHOTS_SHOT_MNE_INSPECT_WINDOW_H

#include <QString>

namespace DOCSHOTS
{

struct ShotSpec;

//=============================================================================================================
/**
 * Make the MNE Inspect window without a host, with its read-only registry, private settings and the MNE sample
 * data, and draw it as renderAnalyzeProfileWindow() does (setup keys `dark`, `tile`, `windows` and `actions`, which
 * take {"drop": [files]} too).
 *
 * @param[in] spec       Shot specification.
 * @param[in] outPath    Destination PNG.
 * @param[out] skipped   Always false.
 * @param[out] err       Diagnostics on failure.
 * @return               True if the PNG was written.
 */
bool renderMneInspectWindow(const ShotSpec& spec, const QString& outPath, bool& skipped, QString& err);

} // namespace DOCSHOTS

#endif // DOCSHOTS_SHOT_MNE_INSPECT_WINDOW_H
