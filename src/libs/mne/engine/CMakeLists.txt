# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(mne_engine
  LANGUAGES CXX
)

set(SOURCES
  application_instance.cpp
  block_executor.cpp
  command_registry.cpp
  command_schema.cpp
  compiled_graph.cpp
  control_channel.cpp
  engine_api.cpp
  engine_error.cpp
  execution_event.cpp
  graph_executor.cpp
  agent_grant.cpp
  mcp_clients.cpp
  model_store_commands.cpp
  node.cpp
  node_parameter.cpp
  node_policy.cpp
  node_registry.cpp
  operation_registry.cpp
  operation_schema.cpp
  registry_loader.cpp
  shared_display_memory.cpp
  project_links.cpp
  update_check.cpp
  update_commands.cpp
  user_settings.cpp
  launcher/autostart.cpp
  launcher/component_manifest.cpp
  launcher/install_layout.cpp
  launcher/launcher.cpp
  launcher/launcher_background.cpp
  launcher/launcher_commands.cpp
  nodes/connectivity_stream.cpp
  nodes/covariance_stream.cpp
  nodes/display_correction.cpp
  nodes/display_output.cpp
  nodes/evoked_stream.cpp
  nodes/filter_stream.cpp
  nodes/forward_stream.cpp
  nodes/head_position_stream.cpp
  nodes/mri_reconstruction_stream.cpp
  nodes/inference_stream.cpp
  nodes/noise_psd_stream.cpp
  nodes/noise_reduction_stream.cpp
  nodes/raw_display_buffer.cpp
  nodes/recording_output.cpp
  nodes/recording_source.cpp
  nodes/sequence_feedback_output.cpp
  nodes/signal_output.cpp
  nodes/source_estimate_stream.cpp
  nodes/stream_output.cpp
  nodes/stream_source.cpp
  nodes/trigger_output.cpp
  nodes/volume_folder_source.cpp
)

set(HEADERS
  application_instance.h
  block_executor.h
  command_registry.h
  command_schema.h
  compiled_graph.h
  control_channel.h
  engine.h
  engine_api.h
  engine_error.h
  engine_global.h
  execution_event.h
  graph_executor.h
  agent_grant.h
  mcp_clients.h
  model_store_commands.h
  node.h
  node_parameter.h
  node_policy.h
  node_registry.h
  operation_registry.h
  operation_schema.h
  registry_loader.h
  shared_display_memory.h
  project_links.h
  update_check.h
  update_commands.h
  user_settings.h
  launcher/autostart.h
  launcher/component_manifest.h
  launcher/install_layout.h
  launcher/launcher.h
  launcher/launcher_background.h
  launcher/launcher_commands.h
  nodes/connectivity_stream.h
  nodes/covariance_stream.h
  nodes/display_correction.h
  nodes/display_output.h
  nodes/evoked_stream.h
  nodes/filter_stream.h
  nodes/forward_stream.h
  nodes/head_position_stream.h
  nodes/mri_reconstruction_stream.h
  nodes/inference_stream.h
  nodes/noise_psd_stream.h
  nodes/noise_reduction_stream.h
  nodes/raw_display_buffer.h
  nodes/recording_output.h
  nodes/recording_source.h
  nodes/sequence_feedback_output.h
  nodes/signal_output.h
  nodes/source_estimate_stream.h
  nodes/stream_output.h
  nodes/stream_source.h
  nodes/trigger_output.h
  nodes/volume_folder_source.h
)

add_library(${PROJECT_NAME} ${SOURCES} ${HEADERS})

target_include_directories(${PROJECT_NAME} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..> $<INSTALL_INTERFACE:include>)

# The public headers use the MNA document, the data model and the dsp, inv and connectivity classes the nodes wrap;
# the stream source reads mne_acq streams and the recording output writes FIFF with mne_acq_fiff, the control channel
# talks TCP with mne_network, the forward node reads the cortical parcellation it clusters by (mne_fs): their headers
# stay out of the public ones
target_link_libraries(${PROJECT_NAME} PRIVATE
    mne_acq
    mne_acq_fiff
    mne_fs
    mne_network)
target_link_libraries(${PROJECT_NAME} PUBLIC
    mne_base
    mne_math
    mne_core
    mne_io
    mne_mna
    mne_ml
    mne_mri
    mne_fwd
    mne_inv
    mne_connectivity
    mne_dsp
    Eigen3::Eigen)

target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_ENGINE_LIBRARY)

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
        DESTINATION include/mne/engine/${_dir}
        COMPONENT ${PROJECT_NAME}_sdk
    )
endforeach()
