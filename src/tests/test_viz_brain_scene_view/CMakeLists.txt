# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_viz_brain_scene_view LANGUAGES CXX)

# Qt-free: the brain scene tree, MRI slices and the brain scene view of every host, drawn with the software renderer
add_executable(${PROJECT_NAME} test_viz_brain_scene_view.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
  mne_viz
  mne_mri
  mne_fwd
  mne_fs
  mne_connectivity
  mne_core
  mne_base
)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS unit
    TIMEOUT 120)
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
