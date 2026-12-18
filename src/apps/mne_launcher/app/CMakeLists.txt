# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# mne_launcher_gui, MNE Launcher's window and background process (T28.3, T28.4, D63): Qt-free, so only the SDL backend
# is built in (BACKENDS sdl); without SDL it runs headless (--headless --control) and as the background process
# without a tray icon. mne_launcher, its twin without a window, is a command-line tool.
cmake_minimum_required(VERSION 3.14)
project(mne_launcher_gui LANGUAGES CXX)

# "MNE-CPP" to people, with the brain of the MNE-CPP logo (scripts/packaging/make_launcher_icons.py): on macOS the app
# bundle mne_launcher_gui.app, which the Dock and the application switcher show as MNE-CPP
mne_add_application(${PROJECT_NAME}
    SOURCES main.cpp
    BACKENDS sdl
    WINDOWS_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons/icon_mne_launcher.ico
    MACOS_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons/mne_launcher.icns
    MACOS_LAYERED_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons/mne_launcher.icon
    BUNDLE_NAME "MNE-CPP"
    BUNDLE_IDENTIFIER org.mne-cpp.launcher)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_launcher_ui)
