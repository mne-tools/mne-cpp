//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     qt_tray.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    make_tray_icon() of mne_viz_qt.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "qt_tray.h"

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::unique_ptr<mne::viz::TrayIcon> mne::viz::qt::make_tray_icon(const viz::TrayIconOptions& /*options*/)
{
    return nullptr;
}
