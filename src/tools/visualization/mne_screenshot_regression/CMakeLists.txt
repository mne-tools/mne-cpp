# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(mne_screenshot_regression LANGUAGES CXX)

# Reading the surfaces, the PNG codec, the comparison and the software renderer (mne_viz) need no Qt; only the
# offscreen brain view does, and it is confined to brain_render_qt.cpp. Without mne_viz_qt the tool reports the
# brain view renderer as unavailable.
add_executable(${PROJECT_NAME} main.cpp brain_render.h brain_render_software.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
    mne_viz
    mne_fs
    mne_base
    Eigen3::Eigen
)

if(TARGET mne_viz_qt)
    find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets)
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets)
    target_sources(${PROJECT_NAME} PRIVATE brain_render_qt.cpp)
    target_link_libraries(${PROJECT_NAME} PRIVATE Qt${QT_VERSION_MAJOR}::Widgets mne_viz_qt)
else()
    target_sources(${PROJECT_NAME} PRIVATE brain_render_unavailable.cpp)
endif()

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
