# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# mne_scan 3.0: the acquisition service (--headless) and the window, in the backend chosen at runtime (--backend qt|sdl,
# D43). Each backend built adds one source file that makes its host; the table of the backends is generated, so the
# code has no conditional on them. Without any backend the executable is the service only.
cmake_minimum_required(VERSION 3.14)
project(mne_scan LANGUAGES CXX)

add_executable(${PROJECT_NAME} main.cpp headless.cpp headless.h scan_backends.h)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(${PROJECT_NAME} PRIVATE mne_scan_ui)

# The default backend comes first: qt when built with Qt, else sdl
set(MNE_SCAN_BACKENDS)
if(MNE_BUILD_QT AND TARGET mne_viz_qt)
    list(APPEND MNE_SCAN_BACKENDS qt)
    target_link_libraries(${PROJECT_NAME} PRIVATE mne_viz_qt)
endif()
if(TARGET mne_viz_sdl)
    list(APPEND MNE_SCAN_BACKENDS sdl)
    target_link_libraries(${PROJECT_NAME} PRIVATE mne_viz_sdl)
endif()
set(MNE_SCAN_BACKEND_ENTRIES "")
foreach(_backend IN LISTS MNE_SCAN_BACKENDS)
    target_sources(${PROJECT_NAME} PRIVATE scan_backend_${_backend}.cpp)
    string(APPEND MNE_SCAN_BACKEND_ENTRIES "mne::ScanWindowBackend{\"${_backend}\", &mne::make_scan_${_backend}_host}, ")
endforeach()
list(LENGTH MNE_SCAN_BACKENDS MNE_SCAN_BACKEND_COUNT)
# Generated outside a src/ path, so the coverage report (which takes src/apps/) does not count it as a source file
configure_file(scan_backends.cpp.in ${CMAKE_BINARY_DIR}/generated/mne_scan/scan_backends.cpp @ONLY)
target_sources(${PROJECT_NAME} PRIVATE ${CMAKE_BINARY_DIR}/generated/mne_scan/scan_backends.cpp)
message(STATUS "mne_scan window backends: ${MNE_SCAN_BACKENDS}")

# The "Sc" icon of MNE Scan
set(MNE_SCAN_ICON_DIR ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons)

# A console program, also on Windows: the service runs headless and the window writes its usage to the console
set_target_properties(${PROJECT_NAME} PROPERTIES WIN32_EXECUTABLE FALSE)
if(WIN32)
    # The icon of the executable
    file(TO_CMAKE_PATH "${MNE_SCAN_ICON_DIR}/icon_mne_scan.ico" _mne_scan_ico)
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/mne_scan_icon.rc "IDI_ICON1 ICON \"${_mne_scan_ico}\"\n")
    target_sources(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/mne_scan_icon.rc)
endif()

# With Qt mne_scan is the app bundle mne_scan.app on macOS. Its executable mne_scan.app/Contents/MacOS/mne_scan
# runs the window in either backend and the service (--headless), and the window starts the service from there;
# bin/mne_scan links to it, so the command line and the tests find mne_scan beside them.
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
