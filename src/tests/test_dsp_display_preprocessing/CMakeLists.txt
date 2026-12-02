# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_dsp_display_preprocessing LANGUAGES CXX)

# Qt-free: the display pre-processing of the viewers is tested without Qt
add_executable(${PROJECT_NAME} test_dsp_display_preprocessing.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
  mne_engine
  mne_dsp
  mne_io
  mne_math
  mne_base
  Eigen3::Eigen
)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS unit
    TIMEOUT 60)
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
