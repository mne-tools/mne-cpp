# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_viz_figure_view LANGUAGES CXX)

# Qt-free: FigureView shows interactive figures and panels with figures without a toolkit
add_executable(${PROJECT_NAME} test_viz_figure_view.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
  mne_viz
  mne_dsp
  mne_io
  mne_base
)

# Golden PNG files; MNE_UPDATE_GOLDEN=1 rewrites them from the current output
target_compile_definitions(${PROJECT_NAME} PRIVATE GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
# Scratch directory of the FigureWriter test
target_compile_definitions(${PROJECT_NAME} PRIVATE OUTPUT_DIR="${CMAKE_CURRENT_BINARY_DIR}")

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
