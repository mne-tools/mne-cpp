//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     qt_window.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ex_viz_workbench --qt: a screen of the workbench in a Qt window with native menus.
 */

#ifndef EX_VIZ_WORKBENCH_QT_WINDOW_H
#define EX_VIZ_WORKBENCH_QT_WINDOW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mockups.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <string>

namespace workbench_example
{

//=============================================================================================================
/**
 * Shows a screen in a Qt window (qt::WorkbenchWindow) with native menus.
 *
 * @param[in] which    Screen to show.
 * @param[in] dark     Recording Dark instead of Clinic Light.
 * @param[in] frames   Frames after which the window closes; 0 or less keeps it open until it is closed.
 * @param[in] data     MNE-sample-data directory.
 *
 * @return The exit code of the Qt event loop.
 *
 * @since 3.0.0
 */
int run_qt_window(Screen which, bool dark, int frames, const std::filesystem::path& data);

//=============================================================================================================
/**
 * Shows a screen in Qt through the toolkit-free host interface (qt::QtWorkbenchHost, run_in_host()), the code that
 * --window runs in SDL.
 *
 * @param[in] which    Screen to show.
 * @param[in] dark     Recording Dark instead of Clinic Light.
 * @param[in] frames   Frames after which the window closes; 0 or less keeps it open until it is closed.
 * @param[in] data     MNE-sample-data directory.
 * @param[in] detach   A tile to detach at the start; empty for none.
 *
 * @return The exit code of run_in_host().
 *
 * @since 3.0.0
 */
int run_qt_host(Screen which, bool dark, int frames, const std::filesystem::path& data, const std::string& detach);

} // namespace workbench_example

#endif // EX_VIZ_WORKBENCH_QT_WINDOW_H
