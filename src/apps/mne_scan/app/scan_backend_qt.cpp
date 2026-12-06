//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_backend_qt.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    `mne_scan --backend qt`: the window in Qt, with native menus and file dialogs (qt::QtWorkbenchHost).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_backends.h"

#include <mne/viz/backends/qt/viz_qt.h>

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::unique_ptr<mne::viz::WorkbenchHost> mne::make_scan_qt_host(const viz::WorkbenchHostOptions& options)
{
    return std::make_unique<viz::qt::QtWorkbenchHost>(options);
}
