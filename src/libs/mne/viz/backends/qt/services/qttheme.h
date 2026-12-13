//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     qttheme.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    The fonts of viz::Theme registered with Qt.
 */

#ifndef VIZ_QT_QTTHEME_H
#define VIZ_QT_QTTHEME_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/qt/viz_qt_global.h>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz::qt
//=============================================================================================================

namespace mne::viz::qt
{

//=============================================================================================================
/**
 * Registers the fonts mne_viz bundles (Source Sans 3, Source Code Pro) with Qt, once per process, so the families
 * of viz::Theme resolve in Qt's font database; before, Qt searched its aliases for them and fell back to other fonts.
 *
 * @since 3.0.0
 */
VIZQTSHARED_EXPORT void register_bundled_fonts();

} // namespace mne::viz::qt

#endif // VIZ_QT_QTTHEME_H
