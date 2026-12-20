# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(mne_viz
  LANGUAGES CXX
)

set(SOURCES
  app/application.cpp
  app/application_frame.cpp
  app/application_session.cpp
  app/application_window.cpp
  app/command_history.cpp
  app/command_model.cpp
  app/window_endpoint.cpp
  app/window_runner.cpp
  app/workbench_root.cpp
  brain/brain_scene_tree.cpp
  brain/brain_scene_view.cpp
  brain/brain_snapshot.cpp
  brain/brainframecomposer.cpp
  brain/brainsurface.cpp
  brain/brain_data_loader.cpp
  brain/dipoleobject.cpp
  brain/electrodeobject.cpp
  brain/geometryinfo.cpp
  brain/mesh_interpolation.cpp
  brain/meshfactory.cpp
  brain/mri_slice_object.cpp
  brain/networkobject.cpp
  brain/polylineobject.cpp
  brain/streams/periodictask.cpp
  brain/streams/sensor_data_worker.cpp
  brain/streams/sensorstreamsession.cpp
  brain/streams/sensor_stream.cpp
  brain/streams/source_stream.cpp
  brain/streams/sensor_interpolation_matrix_worker.cpp
  brain/streams/source_data_worker.cpp
  brain/streams/source_interpolation_matrix_worker.cpp
  brain/streams/stc_loading_worker.cpp
  brain/sensorfieldmapper.cpp
  brain/source_surface_mapping.cpp
  brain/scenestate.cpp
  brain/sourceestimatesession.cpp
  brain/sourceestimateoverlay.cpp
  brain/viewstate.cpp
  figures/average_layout.cpp
  figures/average_layout_figure.cpp
  figures/average_tile.cpp
  figures/bar_chart.cpp
  figures/butterfly_figure.cpp
  figures/butterfly_plot.cpp
  figures/canvas.cpp
  figures/channel_scale.cpp
  figures/colormap.cpp
  figures/figure_placement.cpp
  figures/figure_writer.cpp
  figures/chart_figure.cpp
  figures/filter_response_figure.cpp
  figures/filter_response_plot.cpp
  figures/font_face.cpp
  figures/font_library.cpp
  figures/font_source.cpp
  figures/font_text_metrics.cpp
  figures/image_plot.cpp
  figures/line_chart.cpp
  figures/raster_renderer.cpp
  figures/scene_figure.cpp
  figures/sensor_layout.cpp
  figures/sensor_layout_figure.cpp
  figures/source_colormap.cpp
  figures/spectrum_figure.cpp
  figures/spline_plot.cpp
  figures/svg_renderer.cpp
  figures/system_fonts.cpp
  figures/text_metrics.cpp
  figures/ticks.cpp
  figures/vector_plot.cpp
  figures/theme.cpp
  figures/topo_interpolator.cpp
  figures/topo_map_figure.cpp
  panels/form_view.cpp
  panels/figure_view.cpp
  forms/control_description.cpp
  forms/settings_form.cpp
  panels/average_layout_panel.cpp
  panels/channel_selection_panel.cpp
  panels/compensator_panel.cpp
  panels/connectivity_panel.cpp
  panels/time_frequency_panel.cpp
  panels/panel.cpp
  panels/panel_view.cpp
  panels/projectors_panel.cpp
  panels/spectrum_panel.cpp
  gpu/brain_frame.cpp
  gpu/detail/software_shaders.cpp
  gpu/gpu_frame.cpp
  gpu/software_renderer.cpp
  gpu/trace_frame.cpp
  host/raw_stream_browser.cpp
  host/settings_store.cpp
  host/render_surface.cpp
  host/trace_browser_client.cpp
  host/trace_browser_tools.cpp
  host/trace_tools.cpp
  host/trace_view_client.cpp
  models/channel_table.cpp
  models/evoked_conditions.cpp
  models/item_list.cpp
  models/item_tree.cpp
  models/spectrum_table.cpp
  models/sweep_trace_source.cpp
  report/report.cpp
  views/brain_view_interaction.cpp
  views/brain_view_overlay.cpp
  views/camera.cpp
  views/pane_layout.cpp
  views/ray_picking.cpp
  views/sweep_buffer.cpp
  views/trace_browser.cpp
  views/raw_trace_buffer.cpp
  views/trace_buffer.cpp
  views/trace_geometry.cpp
  views/trace_markers.cpp
  views/trace_view.cpp
  views/view_animator.cpp
  workbench/chrome_painter.cpp
  workbench/icons.cpp
  workbench/surface_compositor.cpp
  workbench/tile_layout.cpp
  workbench/hit_regions.cpp
  workbench/popup_menu.cpp
  workbench/tile_workspace.cpp
  workbench/command_palette.cpp
  workbench/workbench_shell.cpp
  workbench/workbench_shell_dock.cpp
  workbench/window_layout.cpp
  workbench/tray_icon.cpp
  workbench/workbench_host.cpp
  workbench/panel_dock.cpp
  workbench/tool_registry.cpp
)

set(HEADERS
  app/application.h
  app/application_frame.h
  app/application_job.h
  app/application_session.h
  app/application_window.h
  app/command_history.h
  app/command_model.h
  app/window_endpoint.h
  app/window_runner.h
  app/workbench_root.h
  brain/brain_scene_tree.h
  brain/brain_scene_view.h
  brain/brain_snapshot.h
  brain/brainframecomposer.h
  brain/brainsurface.h
  brain/brain_data_loader.h
  brain/dipoleobject.h
  brain/electrodeobject.h
  brain/geometryinfo.h
  brain/instancing.h
  brain/mesh_interpolation.h
  brain/meshfactory.h
  brain/mri_slice_object.h
  brain/networkobject.h
  brain/pickresult.h
  brain/polylineobject.h
  brain/streams/periodictask.h
  brain/streams/sensor_data_worker.h
  brain/streams/sensor_interpolation_matrix_worker.h
  brain/streams/sensor_stream.h
  brain/streams/source_data_worker.h
  brain/streams/source_interpolation_matrix_worker.h
  brain/streams/source_stream.h
  brain/streams/sensorstreamsession.h
  brain/streams/stc_loading_worker.h
  brain/rendertypes.h
  brain/sensorfieldmapper.h
  brain/scenestate.h
  brain/source_surface_mapping.h
  brain/sourceestimateoverlay.h
  brain/sourceestimatesession.h
  brain/surfacekeys.h
  brain/viewstate.h
  figures/average_layout.h
  figures/average_layout_figure.h
  figures/average_tile.h
  figures/bar_chart.h
  figures/butterfly_figure.h
  figures/butterfly_plot.h
  figures/canvas.h
  figures/channel_scale.h
  figures/colormap.h
  figures/display_list.h
  figures/figure_placement.h
  figures/figure_writer.h
  figures/chart_figure.h
  figures/filter_response_figure.h
  figures/filter_response_plot.h
  figures/font_face.h
  figures/font_library.h
  figures/font_source.h
  figures/font_text_metrics.h
  figures/geometry.h
  figures/image_plot.h
  figures/line_chart.h
  figures/raster_renderer.h
  figures/scene_figure.h
  figures/sensor_layout.h
  figures/sensor_layout_figure.h
  figures/source_colormap.h
  figures/spectrum_figure.h
  figures/spline_plot.h
  figures/style.h
  figures/svg_renderer.h
  figures/system_fonts.h
  figures/text_metrics.h
  figures/ticks.h
  figures/topo_interpolator.h
  figures/topo_map_figure.h
  figures/vector_plot.h
  figures/theme.h
  panels/form_view.h
  panels/figure_view.h
  forms/control_description.h
  forms/settings_form.h
  panels/average_layout_panel.h
  panels/channel_selection_panel.h
  panels/compensator_panel.h
  panels/connectivity_panel.h
  panels/time_frequency_panel.h
  panels/panel.h
  panels/panel_view.h
  panels/projectors_panel.h
  panels/spectrum_panel.h
  gpu/brain_frame.h
  gpu/gpu_frame.h
  gpu/software_renderer.h
  gpu/trace_frame.h
  host/dispatcher.h
  host/raw_stream_browser.h
  host/settings_store.h
  host/render_surface.h
  host/trace_browser_client.h
  host/trace_tools.h
  host/trace_view_client.h
  models/channel_table.h
  models/evoked_conditions.h
  models/item_list.h
  models/item_tree.h
  models/spectrum_table.h
  models/sweep_trace_source.h
  report/report.h
  views/brain_view_interaction.h
  views/brain_view_overlay.h
  views/camera.h
  views/input_event.h
  views/pane_layout.h
  views/ray_picking.h
  views/sweep_buffer.h
  views/trace_browser.h
  views/raw_trace_buffer.h
  views/trace_buffer.h
  views/trace_geometry.h
  views/trace_markers.h
  views/trace_source.h
  views/trace_view.h
  views/view_animator.h
  workbench/chrome_painter.h
  workbench/icons.h
  workbench/surface_compositor.h
  workbench/tile_layout.h
  workbench/hit_regions.h
  workbench/popup_menu.h
  workbench/tile_workspace.h
  workbench/command_palette.h
  workbench/workbench_shell.h
  workbench/window_layout.h
  workbench/tray_icon.h
  workbench/workbench_host.h
  workbench/panel_dock.h
  workbench/tool_registry.h
  viz.h
  viz_global.h
)

set(PRIVATE_HEADERS
  figures/detail/bundled_fonts.h
  figures/detail/font_names.h
  figures/detail/text_layout.h
  gpu/detail/software_shaders.h
)

add_library(${PROJECT_NAME} ${SOURCES} ${HEADERS} ${PRIVATE_HEADERS})

# Source Sans 3 and Source Code Pro (SIL OFL 1.1, unmodified) compiled in, so text renders alike everywhere
foreach(_font SourceSans3-Regular SourceSans3-Semibold SourceCodePro-Regular)
  string(REPLACE "-" "" _symbol "k${_font}")
  set(_input ${CMAKE_CURRENT_LIST_DIR}/../../../../resources/fonts/${_font}.ttf)
  set(_output ${CMAKE_CURRENT_BINARY_DIR}/bundled_fonts/${_font}.cpp)
  add_custom_command(OUTPUT ${_output}
    COMMAND ${CMAKE_COMMAND} -DINPUT=${_input} -DOUTPUT=${_output} -DSYMBOL=${_symbol} -DNAMESPACE=mne::viz::detail
            -P ${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/MneEmbedFile.cmake
    DEPENDS ${_input} ${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/MneEmbedFile.cmake
    COMMENT "Embedding ${_font}.ttf"
    VERBATIM)
  target_sources(${PROJECT_NAME} PRIVATE ${_output})
endforeach()
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/MneWarnings.cmake)
mne_warn_on_narrowing(${PROJECT_NAME})

target_include_directories(${PROJECT_NAME} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..> $<INSTALL_INTERFACE:include>)

# Eigen carries the vectors, matrices and quaternions of the 3-D camera and picking; the view models read
# the measurement info of mne_io, the brain view's content reads FreeSurfer surfaces and BEMs, the filter
# panels design kernels with mne_dsp and the sweep traces prepare streamed data with mne_engine's RawDisplayBuffer
target_link_libraries(${PROJECT_NAME} PUBLIC
  mne_base
  mne_math
  mne_io
  mne_fs
  mne_channels
  mne_mri
  mne_fwd
  mne_inv
  mne_connectivity
  mne_engine
  mne_dsp
  Eigen3::Eigen)

target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_VIZ_LIBRARY)

if(NOT BUILD_SHARED_LIBS)
  target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

install(TARGETS ${PROJECT_NAME} ${MNE_CPP_EXPORT_SET}
    RUNTIME DESTINATION bin COMPONENT ${PROJECT_NAME}
    LIBRARY DESTINATION lib COMPONENT ${PROJECT_NAME}
    ARCHIVE DESTINATION lib COMPONENT ${PROJECT_NAME}_sdk
)

# Install public headers for SDK
foreach(_header ${HEADERS})
    get_filename_component(_dir "${_header}" DIRECTORY)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/${_header}"
        DESTINATION include/mne/viz/${_dir}
        COMPONENT ${PROJECT_NAME}_sdk
    )
endforeach()
