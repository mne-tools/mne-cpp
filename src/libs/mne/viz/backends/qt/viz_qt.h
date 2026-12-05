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
 * mne_viz_qt shows the toolkit-free figures, views and view models of mne_viz with Qt: QRhi rendering of GPU frames,
 * widgets and hosts (kit), 2-D plots (plots), viewers (viewers) and the 3-D brain view (3d). It is the only access
 * header that includes Qt; mne/viz/viz.h stays free of it.
 */

#ifndef VIZ_QT_VIZ_QT_H
#define VIZ_QT_VIZ_QT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "qtconversions.h"
#include "qtdispatcher.h"
#include "qtsettingsstore.h"
#include "viz_qt_global.h"

#include "3d/input/raypicker.h"

#include "3d/model/braintreemodel.h"

#include "3d/model/items/abstracttreeitem.h"
#include "3d/model/items/bem_tree_item.h"
#include "3d/model/items/digitizersettreeitem.h"
#include "3d/model/items/digitizertreeitem.h"
#include "3d/model/items/dipoletreeitem.h"
#include "3d/model/items/networktreeitem.h"
#include "3d/model/items/sensortreeitem.h"
#include "3d/model/items/sourcespacetreeitem.h"
#include "3d/model/items/surfacetreeitem.h"

#include "3d/renderable/sliceobject.h"
#include "3d/renderable/videooverlay.h"

#include "3d/scene/multimodalscene.h"
#include "3d/scene/sensor_stream_manager.h"
#include "3d/scene/sourceestimatemanager.h"

#include "3d/view/brainview.h"
#include "3d/view/brainviewcore.h"
#include "3d/view/brainwindow.h"
#include "3d/view/multiviewlayout.h"

#include "kit/itemlistview.h"
#include "kit/itemtreeview.h"
#include "kit/panelwidget.h"
#include "kit/qttheme.h"
#include "kit/render_surface_view.h"
#include "kit/sceneviewport.h"
#include "kit/settingspanel.h"
#include "kit/workbench_window.h"

#include "plots/axes_widget.h"
#include "plots/filterplot.h"
#include "plots/heatmap_plot.h"
#include "plots/lineplot.h"
#include "plots/plot.h"
#include "plots/time_frequency_plot.h"

#include "plots/helpers/figureexporter.h"
#include "plots/helpers/rhiframerenderer.h"
#include "plots/helpers/sceneinput.h"
#include "plots/helpers/scenepainter.h"
#include "plots/helpers/svg_writer.h"

#include "viewers/abstractview.h"
#include "viewers/multiview.h"
#include "viewers/multiviewwindow.h"
#include "viewers/progressview.h"
#include "viewers/quickcontrolview.h"

#include "viewers/helpers/bids_view_model.h"
#include "viewers/helpers/channel_info_model.h"
#include "viewers/helpers/channeldatamodel.h"
#include "viewers/helpers/draggableframelesswidget.h"
#include "viewers/helpers/evoked_set_model.h"
#include "viewers/helpers/preprocessing_operator.h"
#include "viewers/helpers/selectionitem.h"
#include "viewers/helpers/timerulerwidget.h"

#endif // VIZ_QT_VIZ_QT_H
