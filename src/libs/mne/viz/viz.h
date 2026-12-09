//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     viz.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Access header of mne_viz: figures, views, panels, GPU frames, forms, view models and reports without a GUI
 *           toolkit.
 *
 * mne_viz builds on no GUI toolkit, so this header includes no Qt and no SDL; the backends that show its figures and
 * views have access headers of their own, mne/viz/backends/qt/viz_qt.h and mne/viz/backends/sdl/viz_sdl.h.
 */

#ifndef VIZ_VIZ_H
#define VIZ_VIZ_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "viz_global.h"

#include "brain/brain_data_loader.h"
#include "brain/brain_scene_tree.h"
#include "brain/brain_scene_view.h"
#include "brain/brain_snapshot.h"
#include "brain/brainframecomposer.h"
#include "brain/brainsurface.h"
#include "brain/dipoleobject.h"
#include "brain/electrodeobject.h"
#include "brain/geometryinfo.h"
#include "brain/instancing.h"
#include "brain/mesh_interpolation.h"
#include "brain/meshfactory.h"
#include "brain/mri_slice_object.h"
#include "brain/networkobject.h"
#include "brain/pickresult.h"
#include "brain/polylineobject.h"
#include "brain/rendertypes.h"
#include "brain/scenestate.h"
#include "brain/sensorfieldmapper.h"
#include "brain/source_surface_mapping.h"
#include "brain/sourceestimateoverlay.h"
#include "brain/sourceestimatesession.h"
#include "brain/surfacekeys.h"
#include "brain/viewstate.h"

#include "brain/streams/periodictask.h"
#include "brain/streams/sensor_data_worker.h"
#include "brain/streams/sensor_interpolation_matrix_worker.h"
#include "brain/streams/sensor_stream.h"
#include "brain/streams/sensorstreamsession.h"
#include "brain/streams/source_data_worker.h"
#include "brain/streams/source_interpolation_matrix_worker.h"
#include "brain/streams/source_stream.h"
#include "brain/streams/stc_loading_worker.h"

#include "figures/average_layout.h"
#include "figures/average_layout_figure.h"
#include "figures/average_tile.h"
#include "figures/bar_chart.h"
#include "figures/butterfly_figure.h"
#include "figures/butterfly_plot.h"
#include "figures/canvas.h"
#include "figures/channel_scale.h"
#include "figures/chart_figure.h"
#include "figures/colormap.h"
#include "figures/display_list.h"
#include "figures/figure_placement.h"
#include "figures/figure_writer.h"
#include "figures/filter_response_figure.h"
#include "figures/filter_response_plot.h"
#include "figures/font_face.h"
#include "figures/font_library.h"
#include "figures/font_source.h"
#include "figures/font_text_metrics.h"
#include "figures/geometry.h"
#include "figures/image_plot.h"
#include "figures/line_chart.h"
#include "figures/raster_renderer.h"
#include "figures/scene_figure.h"
#include "figures/sensor_layout.h"
#include "figures/sensor_layout_figure.h"
#include "figures/spectrum_figure.h"
#include "figures/spline_plot.h"
#include "figures/style.h"
#include "figures/svg_renderer.h"
#include "figures/system_fonts.h"
#include "figures/text_metrics.h"
#include "figures/theme.h"
#include "figures/ticks.h"
#include "figures/topo_interpolator.h"
#include "figures/topo_map_figure.h"
#include "figures/vector_plot.h"

#include "forms/control_description.h"
#include "forms/settings_form.h"

#include "gpu/brain_frame.h"
#include "gpu/gpu_frame.h"
#include "gpu/software_renderer.h"
#include "gpu/trace_frame.h"

#include "host/dispatcher.h"
#include "host/raw_stream_browser.h"
#include "host/render_surface.h"
#include "host/settings_store.h"
#include "host/trace_browser_client.h"
#include "host/trace_view_client.h"

#include "models/bids_tree.h"
#include "models/channel_table.h"
#include "models/evoked_conditions.h"
#include "models/item_list.h"
#include "models/item_tree.h"
#include "models/spectrum_table.h"
#include "models/sweep_trace_source.h"

#include "panels/apply_to_panel.h"
#include "panels/average_layout_panel.h"
#include "panels/average_selection_panel.h"
#include "panels/averaging_panel.h"
#include "panels/bids_panel.h"
#include "panels/butterfly_panel.h"
#include "panels/channel_selection_panel.h"
#include "panels/compensator_panel.h"
#include "panels/connectivity_panel.h"
#include "panels/control_3d_panel.h"
#include "panels/coregistration_panel.h"
#include "panels/dipole_fit_panel.h"
#include "panels/figure_view.h"
#include "panels/filter_design_panel.h"
#include "panels/filter_settings_panel.h"
#include "panels/form_view.h"
#include "panels/modality_selection_panel.h"
#include "panels/panel.h"
#include "panels/panel_view.h"
#include "panels/projectors_panel.h"
#include "panels/raw_view_panel.h"
#include "panels/scaling_panel.h"
#include "panels/spectrum_panel.h"
#include "panels/time_frequency_panel.h"
#include "panels/trigger_detection_panel.h"

#include "report/report.h"

#include "views/brain_view_interaction.h"
#include "views/brain_view_overlay.h"
#include "views/camera.h"
#include "views/input_event.h"
#include "views/pane_layout.h"
#include "views/raw_trace_buffer.h"
#include "views/ray_picking.h"
#include "views/sweep_buffer.h"
#include "views/trace_browser.h"
#include "views/trace_buffer.h"
#include "views/trace_geometry.h"
#include "views/trace_markers.h"
#include "views/trace_source.h"
#include "views/trace_view.h"
#include "views/view_animator.h"

#include "workbench/chrome_painter.h"
#include "workbench/command_palette.h"
#include "workbench/hit_regions.h"
#include "workbench/icons.h"
#include "workbench/popup_menu.h"
#include "workbench/surface_compositor.h"
#include "workbench/tile_layout.h"
#include "workbench/tile_workspace.h"
#include "workbench/workbench_host.h"
#include "workbench/workbench_shell.h"

#endif // VIZ_VIZ_H
