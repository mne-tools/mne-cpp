# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# mne_scan 3.0: the acquisition service (--headless) and the window, in the backend chosen at runtime (--backend qt|sdl,
# D43), on the shared application frame of mne_viz (D49): mne_add_application() compiles one registration file per
# backend built, so the code has no conditional on them. Without any backend the executable is the service only.
cmake_minimum_required(VERSION 3.14)
project(mne_scan LANGUAGES CXX)

# The "Sc" icon of MNE Scan; the executable mne_scan.app/Contents/MacOS/mne_scan of the bundle runs the window in either
# backend and the service (--headless), and the window starts the service from there
mne_add_application(${PROJECT_NAME}
    SOURCES main.cpp headless.cpp headless.h
    WINDOWS_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons/icon_mne_scan.ico
    MACOS_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons/mne_scan.icns
    MACOS_LAYERED_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons/mne_scan.icon
    BUNDLE_NAME "MNE Scan"
    BUNDLE_IDENTIFIER org.mne-cpp.mne-scan)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(${PROJECT_NAME} PRIVATE mne_scan_ui)

install(FILES
    ${PROJECT_RESOURCES_DIR}/mne_scan/presets.json
    ${PROJECT_RESOURCES_DIR}/mne_scan/contributors.json
    DESTINATION resources/mne_scan COMPONENT applications)
install(DIRECTORY ${PROJECT_RESOURCES_DIR}/mne_scan/setups/
    DESTINATION resources/mne_scan/setups COMPONENT applications)
install(DIRECTORY ${PROJECT_RESOURCES_DIR}/mne_scan/images/
    DESTINATION resources/mne_scan/images COMPONENT applications)
# The SPHARA bases of NoiseReductionStream (resource_path("general/sphara"))
# The scalp and fiducials of fsaverage the Digitize step shows the digitization on, and the MEG helmets around it
foreach(GROUP hpiAlignment sensorSurfaces)
    install(DIRECTORY ${PROJECT_RESOURCES_DIR}/general/${GROUP}/
        DESTINATION resources/general/${GROUP} COMPONENT applications)
endforeach()
install(DIRECTORY ${PROJECT_RESOURCES_DIR}/general/sphara/
    DESTINATION resources/general/sphara COMPONENT applications)
