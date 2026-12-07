# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(mne_screenshot_regression LANGUAGES CXX)

# Toolkit-free: the brain view (mne::viz::BrainSceneView), the software renderer, the surface readers, the PNG codec
# and the comparison all render on the CPU without Qt, a window system or a GPU.
add_executable(${PROJECT_NAME} main.cpp brain_render.h brain_render_view.cpp brain_render_software.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
    mne_viz
    mne_fs
    mne_base
    Eigen3::Eigen
)

set_target_properties(${PROJECT_NAME} PROPERTIES
    MACOSX_BUNDLE FALSE
    WIN32_EXECUTABLE FALSE
)

install(TARGETS ${PROJECT_NAME}
    BUNDLE DESTINATION . COMPONENT applications
    RUNTIME DESTINATION bin COMPONENT applications
    LIBRARY DESTINATION lib COMPONENT applications
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
