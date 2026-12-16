# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(mne_inv LANGUAGES CXX)

set(SOURCES
    minimum_norm/minimum_norm.cpp
    rap_music/music_dipoles.cpp
    rap_music/rap_music.cpp
    rap_music/powell_rap_music.cpp
    source_coupling.cpp
    source_estimate.cpp
    source_estimate_h5.cpp
    mixed_source_estimate.cpp
    source_token.cpp
    dipole_fit/dipole_fit.cpp
    dipole_fit/dipole_fit_data.cpp
    dipole_fit/dipole_fit_settings.cpp
    dipole_fit/dipole_forward.cpp
    dipole_fit/ecd.cpp
    dipole_fit/dipole.cpp
    dipole_fit/dipole_guess_grid.cpp
    hpi/hpi_data_updater.cpp
    hpi/hpi_fit.cpp
    hpi/hpi_dipole_fitter.cpp
    hpi/hpi_model_parameters.cpp
    hpi/hpi_sensor_set.cpp
    hpi/hpi_signal_model.cpp
    beamformer/beamformer.cpp
    beamformer/beamformer_io.cpp
    beamformer/detail/beamformer_compute.cpp
    dipole_fit/detail/evoked_values.cpp
    dipole_fit/detail/noise_covariance.cpp
    dipole_fit/detail/fit_projections.cpp
    dipole_fit/detail/split_gof.cpp
    beamformer/lcmv.cpp
    beamformer/dics.cpp
    sparse/mxne.cpp
    sparse/tf_mxne.cpp
    sparse/gamma_map.cpp
    minimum_norm/cmne.cpp
    minimum_norm/cmne_settings.cpp
    inv_convenience.cpp
    morph/source_morph.cpp
    morph/source_morph_io.cpp
    resolution_matrix.cpp
    label_time_course.cpp
    noise_whitener.cpp
    vector_source_estimate.cpp
    vol_source_estimate.cpp
    inverse_operator.cpp
    minimum_norm/snr_estimate.cpp
    dipole_fit/detail/filtered_raw_reader.cpp
    sss_info.cpp
)

set(HEADERS
    inv.h
    inv_global.h
    minimum_norm/minimum_norm.h
    rap_music/music_dipoles.h
    rap_music/rap_music.h
    rap_music/powell_rap_music.h
    rap_music/music_dipole.h
    source_estimate.h
    source_estimate_h5.h
    mixed_source_estimate.h
    inv_types.h
    source_token.h
    focal_dipole.h
    source_coupling.h
    source_connectivity.h
    dipole_fit/dipole_fit.h
    dipole_fit/dipole_fit_data.h
    dipole_fit/dipole_fit_settings.h
    dipole_fit/dipole_forward.h
    dipole_fit/ecd.h
    dipole_fit/dipole.h
    dipole_fit/dipole_guess_grid.h
    hpi/hpi_data_updater.h
    hpi/hpi_fit.h
    hpi/hpi_dipole_fitter.h
    hpi/hpi_model_parameters.h
    hpi/hpi_sensor_set.h
    hpi/hpi_signal_model.h
    beamformer/beamformer.h
    beamformer/beamformer_io.h
    beamformer/detail/beamformer_compute.h
    beamformer/beamformer_settings.h
    beamformer/lcmv.h
    beamformer/dics.h
    sparse/mxne.h
    sparse/tf_mxne.h
    sparse/gamma_map.h
    minimum_norm/cmne.h
    minimum_norm/cmne_settings.h
    inv_convenience.h
    morph/source_morph.h
    morph/source_morph_io.h
    resolution_matrix.h
    label_time_course.h
    noise_whitener.h
    vector_source_estimate.h
    vol_source_estimate.h
    inverse_operator.h
    minimum_norm/snr_estimate.h
    dipole_fit/dipole_fit_filter_settings.h
    sss_info.h
)

# Implementation details of the dipole fit: built and used by the tests, not installed
set(PRIVATE_HEADERS
    dipole_fit/detail/evoked_values.h
    dipole_fit/detail/filtered_raw_reader.h
    dipole_fit/detail/fit_projections.h
    dipole_fit/detail/noise_covariance.h
    dipole_fit/detail/split_gof.h
)

add_library(${PROJECT_NAME} ${SOURCES} ${HEADERS} ${PRIVATE_HEADERS})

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

# CMNE::train_lstm runs the training script through mne_pybridge, which WebAssembly lacks
if(NOT WASM)
    target_link_libraries(${PROJECT_NAME} PRIVATE mne_pybridge)
endif()

target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_INV_LIBRARY)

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
        DESTINATION include/mne/inv/${_dir}
        COMPONENT ${PROJECT_NAME}_sdk
    )
endforeach()

