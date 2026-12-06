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

# The "Sc" icon of MNE Scan: in app/resources/images/appIcons, else still beside the 2.x application
set(MNE_SCAN_ICON_DIR ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons)
if(NOT EXISTS ${MNE_SCAN_ICON_DIR}/mne_scan.icns)
    set(MNE_SCAN_ICON_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../mne_scan/images/appIcons)
endif()

# A console program, also on Windows: the service runs headless and the window host writes its usage to the console
set_target_properties(${PROJECT_NAME} PROPERTIES WIN32_EXECUTABLE FALSE)
if(WIN32)
    # The icon of the executable
    file(TO_CMAKE_PATH "${MNE_SCAN_ICON_DIR}/icon_mne_scan.ico" _mne_scan_ico)
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/mne_scan_icon.rc "IDI_ICON1 ICON \"${_mne_scan_ico}\"\n")
    target_sources(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/mne_scan_icon.rc)
endif()

# With the window (Qt host) mne_scan is the app bundle mne_scan.app on macOS. Its executable
# mne_scan.app/Contents/MacOS/mne_scan also runs the service (--headless), and the window starts the service from
# there; bin/mne_scan links to it, so the command line, mne_scan_sdl and the tests find mne_scan beside them.
set(MNE_SCAN_BUNDLE OFF)
if(APPLE AND BUILD_MAC_APP_BUNDLE AND MNE_BUILD_QT AND TARGET mne_viz_qt)
    set(MNE_SCAN_BUNDLE ON)
endif()
if(MNE_SCAN_BUNDLE)
    set(MNE_SCAN_MINIMUM_MACOS ${CMAKE_OSX_DEPLOYMENT_TARGET})
    if(NOT MNE_SCAN_MINIMUM_MACOS)
        set(MNE_SCAN_MINIMUM_MACOS 12.0)
    endif()
    target_sources(${PROJECT_NAME} PRIVATE ${MNE_SCAN_ICON_DIR}/mne_scan.icns)
    set_source_files_properties(${MNE_SCAN_ICON_DIR}/mne_scan.icns PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    set_target_properties(${PROJECT_NAME} PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in
        MACOSX_BUNDLE_BUNDLE_NAME "MNE Scan"
        MACOSX_BUNDLE_GUI_IDENTIFIER org.mne-cpp.mne-scan
        MACOSX_BUNDLE_ICON_FILE mne_scan.icns
        MACOSX_BUNDLE_SHORT_VERSION_STRING ${MNE_CPP_VERSION}
        MACOSX_BUNDLE_BUNDLE_VERSION ${MNE_CPP_VERSION}
        MACOSX_BUNDLE_COPYRIGHT "Copyright (c) MNE-CPP Authors. BSD-3-Clause."
    )
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E create_symlink mne_scan.app/Contents/MacOS/mne_scan $<TARGET_BUNDLE_DIR:${PROJECT_NAME}>/../mne_scan
        COMMENT "bin/mne_scan -> mne_scan.app/Contents/MacOS/mne_scan"
        VERBATIM)
else()
    set_target_properties(${PROJECT_NAME} PROPERTIES MACOSX_BUNDLE FALSE)
endif()

install(TARGETS ${PROJECT_NAME}
    BUNDLE DESTINATION bin COMPONENT applications
    RUNTIME DESTINATION bin COMPONENT applications
    LIBRARY DESTINATION lib COMPONENT applications)
if(MNE_SCAN_BUNDLE)
    install(CODE "execute_process(COMMAND \${CMAKE_COMMAND} -E create_symlink mne_scan.app/Contents/MacOS/mne_scan \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/bin/mne_scan\")"
        COMPONENT applications)
endif()
install(FILES
    ${PROJECT_RESOURCES_DIR}/mne_scan/presets.json
    ${PROJECT_RESOURCES_DIR}/mne_scan/contributors.json
    DESTINATION resources/mne_scan COMPONENT applications)
install(DIRECTORY ${PROJECT_RESOURCES_DIR}/mne_scan/setups/
    DESTINATION resources/mne_scan/setups COMPONENT applications)
install(DIRECTORY ${PROJECT_RESOURCES_DIR}/mne_scan/images/
    DESTINATION resources/mne_scan/images COMPONENT applications)
# The SPHARA bases of NoiseReductionStream (resource_path("general/sphara"))
install(DIRECTORY ${PROJECT_RESOURCES_DIR}/general/sphara/
    DESTINATION resources/general/sphara COMPONENT applications)
