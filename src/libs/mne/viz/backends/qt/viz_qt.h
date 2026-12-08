//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     viz_qt.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Access header of mne_viz_qt, the Qt backend of mne_viz, in a single include.
 *
 * mne_viz_qt shows the toolkit-free figures, views, panels and the workbench of mne_viz with Qt: a host
 * (RenderSurfaceView, WorkbenchWindow, QtWorkbenchHost), a QRhi renderer of GPU frames and host services (theme,
 * settings, SVG export of QPainter-drawn widgets). The QWidget forms and views in kit/ and viewers/ remain only for
 * MNE Analyze 2.x and MNE Analyze Studio, which TASK 16 and T15.7 retire. It is the only access header that includes
 * Qt; mne/viz/viz.h stays free of it.
 */

#ifndef VIZ_QT_VIZ_QT_H
#define VIZ_QT_VIZ_QT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "viz_qt_global.h"

#include "host/qt_workbench_host.h"
#include "host/qtdispatcher.h"
#include "host/render_surface_view.h"
#include "host/sceneinput.h"
#include "host/workbench_window.h"

#include "kit/itemlistview.h"
#include "kit/itemtreeview.h"
#include "kit/panelwidget.h"
#include "kit/sceneviewport.h"
#include "kit/settingspanel.h"

#include "renderer/rhiframerenderer.h"
#include "renderer/scenepainter.h"

#include "services/qtconversions.h"
#include "services/qtsettingsstore.h"
#include "services/qttheme.h"
#include "services/svg_writer.h"

#include "viewers/abstractview.h"
#include "viewers/multiview.h"
#include "viewers/multiviewwindow.h"
#include "viewers/progressview.h"

#include "viewers/helpers/bids_view_model.h"
#include "viewers/helpers/channel_info_model.h"
#include "viewers/helpers/evoked_set_model.h"
#include "viewers/helpers/preprocessing_operator.h"
#include "viewers/helpers/selectionitem.h"
#include "viewers/helpers/timerulerwidget.h"

#endif // VIZ_QT_VIZ_QT_H
