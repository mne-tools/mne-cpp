# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# mne_scan_sdl: the window of MNE Scan 3.0 in an SDL3 host (D37 as amended: both hosts are equal). Built when SDL3 is found.
cmake_minimum_required(VERSION 3.14)
project(mne_scan_sdl LANGUAGES CXX)

add_executable(${PROJECT_NAME} main.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_scan_ui mne_viz_sdl)
# The window starts the service, the mne_scan executable next to it
add_dependencies(${PROJECT_NAME} mne_scan)

set_target_properties(${PROJECT_NAME} PROPERTIES
    MACOSX_BUNDLE FALSE
    WIN32_EXECUTABLE FALSE
)

install(TARGETS ${PROJECT_NAME}
    RUNTIME DESTINATION bin COMPONENT applications
    LIBRARY DESTINATION lib COMPONENT applications)
