//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_scene_window_qt.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The Qt host of the example windows.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_scene_window.h"

#include <mne/viz/backends/qt/viz_qt.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::unique_ptr<mne::viz::WorkbenchHost> make_qt_window_host(const mne::viz::WorkbenchHostOptions& options)
{
    //! [qt_workbench_host_usage]
    // A window of Qt behind the toolkit-free host interface: it makes the QApplication and runs its event loop; the
    // window shows any render surface client, e.g. a whole workbench with native menus
    return std::make_unique<mne::viz::qt::QtWorkbenchHost>(options);
    //! [qt_workbench_host_usage]
}
