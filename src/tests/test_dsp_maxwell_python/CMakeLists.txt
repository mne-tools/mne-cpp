# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Qt-free: Maxwell filtering of the MNE sample data against MNE-Python (data/maxwell_oracle.json): maxwell_filter
# (SSS, tSSS), compute_maxwell_basis, find_bad_channels_maxwell, fit_sphere_to_headshape and the fine calibration
cmake_minimum_required(VERSION 3.14)
project(test_dsp_maxwell_python LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 600
    REQUIRES_DATA
        MNE-sample-data/MEG/sample/sample_audvis_raw.fif
        MNE-sample-data/SSS/sss_cal_mgh.dat
        MNE-sample-data/SSS/ct_sparse_mgh.fif)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_dsp_maxwell_python.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE
  mne_dsp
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
