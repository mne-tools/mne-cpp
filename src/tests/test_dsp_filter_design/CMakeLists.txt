# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Qt-free: the filter designer (create_filter, create_notch_filter, apply_filter, filter_characteristics, remez,
# iirfilter, ...) against MNE-Python 1.13 and scipy (data/filter_design_oracle.json) and the sample data filtered
# as raw.filter / raw.notch_filter
cmake_minimum_required(VERSION 3.14)
project(test_dsp_filter_design LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 600
    REQUIRES_DATA
        MNE-sample-data/MEG/sample/sample_audvis_raw.fif)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_dsp_filter_design.cpp)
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
