# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(mne_dsp
  LANGUAGES CXX
)

set(SOURCES
  alpha_feedback_p.h
  channel_interpolation.cpp
  eeg_reference.cpp
  peak_finder.cpp
  projection_reconstruction.cpp
  rank_one_update.cpp
  raw_editing.cpp
  raw_filter.cpp
  raw_processing.cpp
  recursive_covariance.cpp
  simulate.cpp
  sphara.cpp
  surface_laplacian.cpp
  trigger_edge.cpp
  universal_brain_preprocessor.cpp
  xdawn.cpp
  decoder_io.cpp
  artifacts/annotate_artifact.cpp
  artifacts/asr_p.h
  artifacts/gradient_remover.cpp
  artifacts/artifact_detector.cpp
  artifacts/bad_channel_detector.cpp
  artifacts/bad_channels_lof.cpp
  artifacts/bridged_electrodes.cpp
  artifacts/eog_regression.cpp
  artifacts/eog_regression_io.cpp
  artifacts/stim_artifact.cpp
  filter/cosine_filter.cpp
  filter/filter_chpi.cpp
  filter/filter_design.cpp
  filter/filter_kernel.cpp
  filter/filter_kernel_file.cpp
  filter/fir_design.cpp
  filter/fir_convolution_p.h
  filter/fir_filter.cpp
  filter/fir_stream_filter.cpp
  filter/iir_design.cpp
  filter/iir_filter.cpp
  filter/overlap_add_filter.cpp
  filter/parks_mcclellan.cpp
  filter/resample.cpp
  filter/signal_transforms.cpp
  ica/extended_infomax.cpp
  ica/ica.cpp
  ica/infomax.cpp
  ica/orica.cpp
  ica/picard_ica.cpp
  sss/bad_channels_maxwell.cpp
  sss/fine_calibration.cpp
  sss/maxwell_filter.cpp
  sss/movement_compensation.cpp
  tfr/average_tfr.cpp
  tfr/cross_spectral_density.cpp
  tfr/dpss.cpp
  tfr/spectrogram.cpp
  tfr/spectrum.cpp
  tfr/tfr_io.cpp
)

set(HEADERS
  dsp.h
  dsp_global.h
  channel_interpolation.h
  eeg_reference.h
  peak_finder.h
  projection_reconstruction.h
  rank_one_update.h
  raw_editing.h
  raw_filter.h
  raw_processing.h
  recursive_covariance.h
  simulate.h
  sphara.h
  surface_laplacian.h
  trigger_edge.h
  universal_brain_preprocessor.h
  xdawn.h
  decoder_io.h
  artifacts/annotate_artifact.h
  artifacts/gradient_remover.h
  artifacts/artifact_detector.h
  artifacts/bad_channel_detector.h
  artifacts/bad_channels_lof.h
  artifacts/bridged_electrodes.h
  artifacts/eog_regression.h
  artifacts/eog_regression_io.h
  artifacts/stim_artifact.h
  filter/cosine_filter.h
  filter/filter_chpi.h
  filter/filter_design.h
  filter/filter_kernel.h
  filter/filter_kernel_file.h
  filter/fir_design.h
  filter/fir_filter.h
  filter/fir_stream_filter.h
  filter/iir_design.h
  filter/iir_filter.h
  filter/overlap_add_filter.h
  filter/parks_mcclellan.h
  filter/resample.h
  filter/signal_transforms.h
  ica/extended_infomax.h
  ica/ica.h
  ica/infomax.h
  ica/picard_ica.h
  sss/bad_channels_maxwell.h
  sss/fine_calibration.h
  sss/maxwell_filter.h
  sss/movement_compensation.h
  tfr/average_tfr.h
  tfr/cross_spectral_density.h
  tfr/dpss.h
  tfr/spectrogram.h
  tfr/spectrum.h
  tfr/tfr_io.h
)

add_library(${PROJECT_NAME} ${SOURCES} ${HEADERS})

target_include_directories(${PROJECT_NAME} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..> $<INSTALL_INTERFACE:include>)

set(MNE_LIBS_REQUIRED
    mne_base
    mne_math
    mne_io
    mne_connectivity
    mne_fwd
    mne_inv
    mne_ml
    mne_stats
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    ${MNE_LIBS_REQUIRED}
    Eigen3::Eigen)

target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_DSP_LIBRARY)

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
        DESTINATION include/mne/dsp/${_dir}
        COMPONENT ${PROJECT_NAME}_sdk
    )
endforeach()
