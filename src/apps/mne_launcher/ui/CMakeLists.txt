# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# The window of MNE Launcher (T28.3, D63): the catalog as cards in a grid or rows of a list, the details of a
# component, the settings and the palette, drawn entirely by mne_viz on the shared application frame. No Qt and no
# SDL: mne_launcher_gui shows it with the SDL backend, or serves it headless.
cmake_minimum_required(VERSION 3.14)
project(mne_launcher_ui LANGUAGES CXX)

add_library(${PROJECT_NAME} STATIC
    launcher_catalog_figure.cpp launcher_catalog_figure.h
    launcher_window.cpp launcher_window.h)
target_include_directories(${PROJECT_NAME} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(${PROJECT_NAME} PUBLIC mne_launcher_core mne_viz mne_engine mne_base)

# The icons of the window and of the applications in the catalog, compiled in: the launcher shows them before any
# application is installed
set(_apps ${CMAKE_CURRENT_SOURCE_DIR}/../..)
mne_embed_resource(${PROJECT_NAME} FILE ${CMAKE_CURRENT_SOURCE_DIR}/../app/resources/images/appIcons/icon_mne_launcher_256x256.png FUNCTION mne::launcher_icon_png)
mne_embed_resource(${PROJECT_NAME} FILE ${_apps}/mne_scan/app/resources/images/appIcons/icon_mne_scan_128x128.png FUNCTION mne::launcher_icon_scan_png)
mne_embed_resource(${PROJECT_NAME} FILE ${_apps}/mne_analyze/app/resources/images/appIcons/icon_mne-analyze_128x128.png FUNCTION mne::launcher_icon_analyze_png)
mne_embed_resource(${PROJECT_NAME} FILE ${_apps}/mne_browse/Resources/Images/ApplicationIcons/icon_browse_128x128.png FUNCTION mne::launcher_icon_browse_png)
mne_embed_resource(${PROJECT_NAME} FILE ${_apps}/mne_anonymize/app/resources/images/appIcons/icon_mne_anonymize_128x128.png FUNCTION mne::launcher_icon_anonymize_png)
mne_embed_resource(${PROJECT_NAME} FILE ${_apps}/mne_digitize/app/resources/images/appIcons/icon_mne_digitize_128x128.png FUNCTION mne::launcher_icon_digitize_png)
mne_embed_resource(${PROJECT_NAME} FILE ${_apps}/mne_inspect/resources/images/appIcons/icon_mne_inspect_128x128.png FUNCTION mne::launcher_icon_inspect_png)
set_target_properties(${PROJECT_NAME} PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PUBLIC STATICBUILD)
endif()
