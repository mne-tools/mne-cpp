//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     qt_tray.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    make_tray_icon() of mne_viz_qt: the Qt backend offers no tray icon (MNE Launcher's background process,
 *           the only user, is built with the SDL backend, D63).
 */

#ifndef VIZ_QT_QT_TRAY_H
#define VIZ_QT_QT_TRAY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/qt/viz_qt_global.h>

#include <mne/viz/workbench/tray_icon.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz::qt
//=============================================================================================================

namespace mne::viz::qt
{

//=============================================================================================================
/**
 * @param[in] options   The icon, its tooltip and menu.
 *
 * @return nullptr: the Qt backend has no tray icon.
 *
 * @since 3.0.0
 */
VIZQTSHARED_EXPORT std::unique_ptr<viz::TrayIcon> make_tray_icon(const viz::TrayIconOptions& options);

} // namespace mne::viz::qt

#endif // VIZ_QT_QT_TRAY_H
