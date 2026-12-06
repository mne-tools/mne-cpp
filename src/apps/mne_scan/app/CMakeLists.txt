# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# mne_scan 3.0: the acquisition service (--headless); the window follows (P6) as a client of the same service.
cmake_minimum_required(VERSION 3.14)
project(mne_scan LANGUAGES CXX)

add_executable(${PROJECT_NAME} main.cpp headless.cpp headless.h)

target_link_libraries(${PROJECT_NAME} PRIVATE mne_scan_core)

set_target_properties(${PROJECT_NAME} PROPERTIES
    MACOSX_BUNDLE FALSE
    WIN32_EXECUTABLE FALSE
)

install(TARGETS ${PROJECT_NAME}
    RUNTIME DESTINATION bin COMPONENT applications
    LIBRARY DESTINATION lib COMPONENT applications)
install(FILES
    ${PROJECT_RESOURCES_DIR}/mne_scan/presets.json
    DESTINATION resources/mne_scan COMPONENT applications)
install(DIRECTORY ${PROJECT_RESOURCES_DIR}/mne_scan/setups/
    DESTINATION resources/mne_scan/setups COMPONENT applications)
