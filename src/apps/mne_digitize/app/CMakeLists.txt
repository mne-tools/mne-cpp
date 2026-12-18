# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# mne_digitize, MNE Digitize on the shared application frame (D49, D59): mne_add_application() compiles one
# registration file per backend built, so the window opens in Qt or SDL (--backend) and runs headless
# (--headless --control) also without either.
cmake_minimum_required(VERSION 3.14)
project(mne_digitize LANGUAGES CXX)

# The "Dg" icon of MNE Digitize; with Qt on macOS the bundle mne_digitize.app, bin/mne_digitize links to its executable
mne_add_application(${PROJECT_NAME}
    SOURCES main.cpp
    WINDOWS_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons/icon_mne_digitize.ico
    MACOS_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons/mne_digitize.icns
    MACOS_LAYERED_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons/mne_digitize.icon
    BUNDLE_NAME "MNE Digitize"
    BUNDLE_IDENTIFIER org.mne-cpp.mne-digitize)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_digitize_ui)

# The logo of the window, and the scalp and fiducials of fsaverage the digitization is shown on
install(DIRECTORY ${PROJECT_RESOURCES_DIR}/mne_digitize/
    DESTINATION resources/mne_digitize COMPONENT applications)
install(DIRECTORY ${PROJECT_RESOURCES_DIR}/general/hpiAlignment/
    DESTINATION resources/general/hpiAlignment COMPONENT applications)
