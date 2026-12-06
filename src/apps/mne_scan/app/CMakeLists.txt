# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# mne_scan 3.0: the acquisition service (--headless) and, with Qt, the window's Qt host (the default without --headless).
# Without Qt the executable is the service only; mne_scan_sdl hosts the window then.
cmake_minimum_required(VERSION 3.14)
project(mne_scan LANGUAGES CXX)

add_executable(${PROJECT_NAME} main.cpp headless.cpp headless.h)

if(MNE_BUILD_QT AND TARGET mne_viz_qt)
    set(CMAKE_AUTOMOC ON)
    find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Core Gui Widgets)
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Gui Widgets)
    target_sources(${PROJECT_NAME} PRIVATE qt_host.cpp qt_host.h)
    target_link_libraries(${PROJECT_NAME} PRIVATE mne_scan_ui mne_viz_qt Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets)
    target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_SCAN_QT)
else()
    # With the window, mne_scan_core comes through mne_scan_ui; linking it again made the linker see it twice
    target_link_libraries(${PROJECT_NAME} PRIVATE mne_scan_core)
endif()

set_target_properties(${PROJECT_NAME} PROPERTIES
    MACOSX_BUNDLE FALSE
    WIN32_EXECUTABLE FALSE
)

install(TARGETS ${PROJECT_NAME}
    RUNTIME DESTINATION bin COMPONENT applications
    LIBRARY DESTINATION lib COMPONENT applications)
install(FILES
    ${PROJECT_RESOURCES_DIR}/mne_scan/presets.json
    ${PROJECT_RESOURCES_DIR}/mne_scan/contributors.json
    DESTINATION resources/mne_scan COMPONENT applications)
install(DIRECTORY ${PROJECT_RESOURCES_DIR}/mne_scan/setups/
    DESTINATION resources/mne_scan/setups COMPONENT applications)
install(DIRECTORY ${PROJECT_RESOURCES_DIR}/mne_scan/images/
    DESTINATION resources/mne_scan/images COMPONENT applications)
