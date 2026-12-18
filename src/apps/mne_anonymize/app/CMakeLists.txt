# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# mne_anonymize_gui, the window of MNE Anonymize, on the shared application frame (D49): mne_add_application()
# compiles one registration file per backend built, so the window opens in Qt or SDL (--backend) and runs headless
# (--headless --control) also without either. The command line is mne_anonymize (src/tools/preprocessing).
cmake_minimum_required(VERSION 3.14)
project(mne_anonymize_gui LANGUAGES CXX)

# The "Az" icon of MNE Anonymize; with Qt on macOS the bundle mne_anonymize_gui.app, bin/mne_anonymize_gui links to it
mne_add_application(${PROJECT_NAME}
    SOURCES main.cpp
    WINDOWS_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons/icon_mne_anonymize.ico
    MACOS_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons/mne_anonymize.icns
    MACOS_LAYERED_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons/mne_anonymize.icon
    BUNDLE_NAME "MNE Anonymize"
    BUNDLE_IDENTIFIER org.mne-cpp.mne-anonymize
    BROWSER_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons/icon_mne_anonymize_1024x1024.png)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_anonymize_ui)

install(DIRECTORY ${PROJECT_RESOURCES_DIR}/mne_anonymize/
    DESTINATION resources/mne_anonymize COMPONENT applications)
