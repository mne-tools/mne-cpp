# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# The window of MNE Launcher, "MNE-CPP" to people (T28.3, D63): the catalog as cards in a grid or rows of a list, the
# details of a component, the settings, About and the palette, drawn entirely by mne_viz on the shared application
# frame, and its icon in the menu bar or tray. No Qt and no SDL: mne_launcher_gui shows it with the SDL backend, or
# serves it headless.
cmake_minimum_required(VERSION 3.14)
project(mne_launcher_ui LANGUAGES CXX)

add_library(${PROJECT_NAME} STATIC
    launcher_catalog_figure.cpp launcher_catalog_figure.h
    launcher_menu_bar.cpp launcher_menu_bar.h
    launcher_window.cpp launcher_window.h)
target_include_directories(${PROJECT_NAME} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(${PROJECT_NAME} PUBLIC mne_launcher_core mne_viz mne_engine mne_base PRIVATE mne_ml)

# The icons of the window (the brain of the MNE-CPP logo), of its menu-bar and tray icon and of the applications and
# components in the catalog, compiled in: the launcher shows them before anything is installed
# (scripts/packaging/make_launcher_icons.py renders the launcher's and the components')
set(_apps ${CMAKE_CURRENT_SOURCE_DIR}/../..)
set(_icons ${CMAKE_CURRENT_SOURCE_DIR}/../app/resources/images/appIcons)
set(_components ${CMAKE_CURRENT_SOURCE_DIR}/../../../../resources/components/images)
mne_embed_resource(${PROJECT_NAME} FILE ${_icons}/icon_mne_launcher_256x256.png FUNCTION mne::launcher_icon_png)
mne_embed_resource(${PROJECT_NAME} FILE ${_icons}/icon_mne_launcher_menubar_mask_44x44.png FUNCTION mne::launcher_menubar_mask_png)
mne_embed_resource(${PROJECT_NAME} FILE ${_icons}/icon_mne_launcher_tray_64x64.png FUNCTION mne::launcher_tray_png)
mne_embed_resource(${PROJECT_NAME} FILE ${_icons}/icon_mne_launcher_tray_mask_64x64.png FUNCTION mne::launcher_tray_mask_png)
mne_embed_resource(${PROJECT_NAME} FILE ${_components}/icon_tools_128x128.png FUNCTION mne::launcher_icon_tools_png)
mne_embed_resource(${PROJECT_NAME} FILE ${_components}/icon_sdk_128x128.png FUNCTION mne::launcher_icon_sdk_png)
mne_embed_resource(${PROJECT_NAME} FILE ${_components}/icon_sample-data_128x128.png FUNCTION mne::launcher_icon_sample_data_png)
mne_embed_resource(${PROJECT_NAME} FILE ${_components}/icon_models_128x128.png FUNCTION mne::launcher_icon_models_png)
mne_embed_resource(${PROJECT_NAME} FILE ${_components}/icon_python-env_128x128.png FUNCTION mne::launcher_icon_python_env_png)
mne_embed_resource(${PROJECT_NAME} FILE ${_components}/icon_runtime_128x128.png FUNCTION mne::launcher_icon_runtime_png)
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
