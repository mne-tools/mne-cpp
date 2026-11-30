# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Dummy 3D hosted view extension widgets for MNE Analyze Studio.

cmake_minimum_required(VERSION 3.15)
project(mne_analyze_studio_dummy_3d_extension LANGUAGES CXX)

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(QT_REQUIRED_COMPONENTS Core Widgets)
find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS ${QT_REQUIRED_COMPONENTS})
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS ${QT_REQUIRED_COMPONENTS})

add_library(mne_analyze_studio_dummy_3d_extension_widgets ${MNE_ANALYZE_STUDIO_LIB_TYPE}
    dummy3dhostedviewwidget.cpp
    dummy3dhostedviewwidget.h
)

mne_analyze_studio_configure_library_target(mne_analyze_studio_dummy_3d_extension_widgets)

set(QT_REQUIRED_COMPONENT_LIBS ${QT_REQUIRED_COMPONENTS})
list(TRANSFORM QT_REQUIRED_COMPONENT_LIBS PREPEND "Qt${QT_VERSION_MAJOR}::")

target_include_directories(mne_analyze_studio_dummy_3d_extension_widgets PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(mne_analyze_studio_dummy_3d_extension_widgets PRIVATE STATICBUILD)
endif()

target_link_libraries(mne_analyze_studio_dummy_3d_extension_widgets PUBLIC
    ${QT_REQUIRED_COMPONENT_LIBS}
    mne_analyze_studio_sdk
    mne_viz_qt
    mne_io
    mne_fs
    mne_mne
    mne_fwd
    Eigen3::Eigen
)
