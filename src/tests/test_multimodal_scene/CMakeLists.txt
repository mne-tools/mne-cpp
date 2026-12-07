# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_multimodal_scene LANGUAGES CXX)

# Qt-free: the scene state shared by the views, docks and plugins of MNE Inspect, MNE Align and MNE Analyze
add_executable(${PROJECT_NAME} test_multimodal_scene.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
    mne_viz
    mne_channels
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
