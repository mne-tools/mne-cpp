# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# mne_browse 3.0 (D46, TASK 21) on the shared application frame (D49): mne_add_application() compiles one registration
# file per backend built, so the window opens in Qt or SDL (--backend) and runs headless (--headless --control) also
# without either.
cmake_minimum_required(VERSION 3.14)
project(mne_browse LANGUAGES CXX)

set(MNE_BROWSE_ICONS ${CMAKE_CURRENT_SOURCE_DIR}/../Resources/Images/ApplicationIcons)

# The "Br" icon of MNE Browse; with Qt on macOS the bundle mne_browse.app, bin/mne_browse links to its executable
mne_add_application(${PROJECT_NAME}
    SOURCES main.cpp
    WINDOWS_ICON ${MNE_BROWSE_ICONS}/icon_browse.ico
    MACOS_ICON ${MNE_BROWSE_ICONS}/mne_browse.icns
    MACOS_LAYERED_ICON ${MNE_BROWSE_ICONS}/mne_browse.icon
    BUNDLE_NAME "MNE Browse"
    BUNDLE_IDENTIFIER org.mne-cpp.mne-browse
    BROWSER_ICON ${MNE_BROWSE_ICONS}/icon_browse_1024x1024.png
    BROWSER_RESOURCES general/selectionGroups general/2DLayouts)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_browse_ui)

foreach(GROUP selectionGroups 2DLayouts)
    install(DIRECTORY ${PROJECT_RESOURCES_DIR}/general/${GROUP}/
        DESTINATION resources/general/${GROUP} COMPONENT applications)
endforeach()
