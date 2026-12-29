# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Qt-free: editing, annotating, SSP and bad-channel interpolation of the MNE sample data against MNE-Python
# (data/preprocessing_oracle.json): Raw.pick/crop/rename/drop/reorder/add_channels/append/rescale, set_channel_types,
# annotate_nan, annotate_break, crop_by_annotations, compute_proj_ecg/eog and interpolate_bads
cmake_minimum_required(VERSION 3.14)
project(test_dsp_preprocessing_python LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 600
    REQUIRES_DATA
        MNE-sample-data/MEG/sample/sample_audvis_raw.fif)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_dsp_preprocessing_python.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE
  mne_dsp
  mne_math
  mne_io
  mne_core
  mne_base
  Eigen3::Eigen
)
target_compile_definitions(${PROJECT_NAME} PRIVATE DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
