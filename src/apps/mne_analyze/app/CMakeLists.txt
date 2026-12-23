# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# mne_analyze 3.0 (D55): the window and views drawn by mne_viz (mne_analyze_app, no Qt and no SDL) and the executable
# on the shared application frame (D49): mne_add_application() compiles one registration file per backend built,
# so the window opens in Qt or SDL (--backend) and runs headless (--headless --control) also without either.
cmake_minimum_required(VERSION 3.14)
project(mne_analyze LANGUAGES CXX)

set(APP_SOURCES
    analyze_brain_scene.cpp
    analyze_tools.cpp
    analyze_views.cpp
    analyze_window.cpp
)

set(APP_HEADERS
    analyze_brain_scene.h
    analyze_tools.h
    analyze_views.h
    analyze_window.h
)

add_library(mne_analyze_app STATIC ${APP_SOURCES} ${APP_HEADERS})
target_include_directories(mne_analyze_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(mne_analyze_app PUBLIC mne_analyze_core mne_viz mne_io Eigen3::Eigen)
set_target_properties(mne_analyze_app PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(mne_analyze_app PUBLIC STATICBUILD)
endif()

# The standalone Inspect page needs mne_analyze_app, not the Analyze executable.
if(NOT BUILD_MNE_ANALYZE)
    return()
endif()

# The "An" icon of MNE Analyze; with Qt on macOS the bundle mne_analyze.app, bin/mne_analyze links to its executable
mne_add_application(${PROJECT_NAME}
    SOURCES main.cpp
    WINDOWS_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons/icon_mne-analyze.ico
    MACOS_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons/mne_analyze.icns
    MACOS_LAYERED_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons/mne_analyze.icon
    BUNDLE_NAME "MNE Analyze"
    BUNDLE_IDENTIFIER org.mne-cpp.mne-analyze
    BROWSER_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons/icon_mne-analyze_1024x1024.png
    BROWSER_RESOURCES general/coilDefinitions general/sensorSurfaces general/selectionGroups general/2DLayouts general/hpiAlignment
                      general/surf2bem)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_analyze_app)
