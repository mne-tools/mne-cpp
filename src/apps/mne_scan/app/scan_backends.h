//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_backends.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The window backends of mne_scan (D43): one source file per backend makes its host, and CMake generates
 *           the table of the backends built (scan_backends.cpp.in), so the choice needs no conditional code.
 */

#ifndef MNE_SCAN_BACKENDS_H
#define MNE_SCAN_BACKENDS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/viz.h>
#include <scan_window_host.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <span>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Makes the Qt host of the window (scan_backend_qt.cpp, built with Qt).
 *
 * @param[in] options   Title, size and icon of the main window.
 *
 * @return The host.
 *
 * @since 3.0.0
 */
std::unique_ptr<viz::WorkbenchHost> make_scan_qt_host(const viz::WorkbenchHostOptions& options);

//=============================================================================================================
/**
 * Makes the SDL host of the window (scan_backend_sdl.cpp, built with SDL3).
 *
 * @param[in] options   Title and size of the main window.
 *
 * @return The host; SDLHost::is_open() says whether its window opened.
 *
 * @since 3.0.0
 */
std::unique_ptr<viz::WorkbenchHost> make_scan_sdl_host(const viz::WorkbenchHostOptions& options);

//=============================================================================================================
/**
 * @return The backends this mne_scan is built with, the default first: qt, then sdl.
 *
 * @since 3.0.0
 */
std::span<const ScanWindowBackend> scan_window_backends();

} // namespace mne

#endif // MNE_SCAN_BACKENDS_H
