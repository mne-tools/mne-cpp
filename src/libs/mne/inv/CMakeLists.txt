# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(mne_inv LANGUAGES CXX)

set(SOURCES
    minimum_norm/inv_minimum_norm.cpp
    rap_music/inv_rap_music.cpp
    rap_music/inv_pwl_rap_music.cpp
    rap_music/inv_dipole.cpp
    rap_music/inv_trap_music.cpp
    inv_source_coupling.cpp
    inv_source_estimate.cpp
    inv_source_estimate_token.cpp
    dipole_fit/inv_dipole_fit.cpp
    dipole_fit/inv_dipole_fit_data.cpp
    dipole_fit/inv_dipole_fit_settings.cpp
    dipole_fit/inv_dipole_forward.cpp
    dipole_fit/inv_ecd.cpp
    dipole_fit/inv_ecd_set.cpp
    dipole_fit/inv_guess_data.cpp
    hpi/inv_hpi_data_updater.cpp
    hpi/inv_hpi_fit.cpp
    hpi/inv_hpi_fit_data.cpp
    hpi/inv_hpi_model_parameters.cpp
    hpi/inv_sensor_set.cpp
    hpi/inv_signal_model.cpp
    beamformer/inv_beamformer.cpp
    beamformer/inv_beamformer_compute.cpp
    beamformer/inv_lcmv.cpp
    beamformer/inv_dics.cpp
    sparse/inv_mxne.cpp
    sparse/inv_tf_mxne.cpp
    sparse/inv_gamma_map.cpp
    inv_source_estimate_io.cpp
    minimum_norm/inv_cmne.cpp
    minimum_norm/inv_cmne_settings.cpp
    inv_convenience.cpp
    morph/source_morph.cpp
    inv_resolution_matrix.cpp
    inv_label_time_course.cpp
    inv_vector_source_estimate.cpp
    inv_volume_source_estimate.cpp
    inv_meas_data.cpp
    inv_meas_data_set.cpp
    inv_operator.cpp
    inv_mne_data.cpp
    inv_cortical_map.cpp
    inv_raw_data.cpp
    inv_raw_info.cpp
    inv_raw_buf_def.cpp
    inv_ch_selection.cpp
    inv_event_list.cpp
    inv_deriv.cpp
    inv_deriv_set.cpp
    inv_sparse_named_matrix.cpp
    inv_cov_matrix.cpp
    inv_proj_op.cpp
    inv_named_vector.cpp
    inv_sss_data.cpp
)

set(HEADERS
    inv_global.h
    minimum_norm/inv_minimum_norm.h
    rap_music/inv_rap_music.h
    rap_music/inv_pwl_rap_music.h
    rap_music/inv_dipole.h
    rap_music/inv_trap_music.h
    inv_source_estimate.h
    inv_source_estimate_token.h
    inv_types.h
    inv_token.h
    inv_focal_dipole.h
    inv_source_coupling.h
    inv_connectivity.h
    dipole_fit/inv_dipole_fit.h
    dipole_fit/inv_dipole_fit_data.h
    dipole_fit/inv_dipole_fit_settings.h
    dipole_fit/inv_dipole_forward.h
    dipole_fit/inv_ecd.h
    dipole_fit/inv_ecd_set.h
    dipole_fit/inv_guess_data.h
    hpi/inv_hpi_data_updater.h
    hpi/inv_hpi_fit.h
    hpi/inv_hpi_fit_data.h
    hpi/inv_hpi_model_parameters.h
    hpi/inv_sensor_set.h
    hpi/inv_signal_model.h
    beamformer/inv_beamformer.h
    beamformer/inv_beamformer_compute.h
    beamformer/inv_beamformer_settings.h
    beamformer/inv_lcmv.h
    beamformer/inv_dics.h
    sparse/inv_mxne.h
    sparse/inv_tf_mxne.h
    sparse/inv_gamma_map.h
    inv_source_estimate_io.h
    minimum_norm/inv_cmne.h
    minimum_norm/inv_cmne_settings.h
    inv_convenience.h
    morph/source_morph.h
    inv_resolution_matrix.h
    inv_label_time_course.h
    inv_vector_source_estimate.h
    inv_volume_source_estimate.h
    inv_meas_data.h
    inv_meas_data_set.h
    inv_operator.h
    inv_mne_data.h
    inv_cortical_map.h
    inv_raw_data.h
    inv_raw_info.h
    inv_raw_buf_def.h
    inv_ch_selection.h
    inv_event_list.h
    inv_event.h
    inv_filter_def.h
    inv_deriv.h
    inv_deriv_set.h
    inv_sparse_named_matrix.h
    inv_cov_matrix.h
    inv_proj_op.h
    inv_named_vector.h
    inv_sss_data.h
)

add_library(${PROJECT_NAME} ${SOURCES} ${HEADERS})

target_include_directories(${PROJECT_NAME} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..> $<INSTALL_INTERFACE:include>)

set(MNE_LIBS_REQUIRED 
    mne_base
    mne_math
    mne_io
    mne_channels
    mne_fs
    mne_fwd
    mne_ml
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    ${MNE_LIBS_REQUIRED}
    Eigen3::Eigen)

# InvCMNE::train_lstm runs the training script through mne_pybridge, which WebAssembly lacks
if(NOT WASM)
    target_link_libraries(${PROJECT_NAME} PRIVATE mne_pybridge)
endif()

target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_INV_LIBRARY)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

install(TARGETS ${PROJECT_NAME} ${MNE_CPP_EXPORT_SET}
    RUNTIME DESTINATION bin COMPONENT runtime
    LIBRARY DESTINATION lib COMPONENT runtime
    ARCHIVE DESTINATION lib COMPONENT sdk
)

# Install public headers for SDK
foreach(_header ${HEADERS})
    get_filename_component(_dir "${_header}" DIRECTORY)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/${_header}"
        DESTINATION include/mne/inv/${_dir}
        COMPONENT sdk
    )
endforeach()

