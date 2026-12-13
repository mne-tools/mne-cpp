# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#==============================================================================================================
# @file     CMakeLists.txt
# @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
# @since    2.3.0
# @date     May, 2026
# @brief    Build file for the mne_doc_shots documentation screenshot tool.
#==============================================================================================================

cmake_minimum_required(VERSION 3.15)
project(mne_doc_shots LANGUAGES CXX)

# On Windows, emit the executable next to the MNE runtime DLLs it links against
# (mne_viz_qt, mne_io, mne_analyze_app, …) so the loader can resolve
# them. Without this the tool lands in its own build subtree with no DLLs
# beside it and not on PATH; the missing-DLL loader dialog then blocks the
# process forever on headless CI, and test_doc_shots — which spawns the tool —
# times out. Elsewhere the build-tree RPATH already handles this. Mirrors
# src/apps/CMakeLists.txt; BINARY_OUTPUT_DIRECTORY is set in
# src/CMakeLists.txt but that is a sibling scope, so fall back to its default.
if(WIN32)
    if(NOT DEFINED BINARY_OUTPUT_DIRECTORY)
        set(BINARY_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/out/${CMAKE_BUILD_TYPE})
    endif()
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${BINARY_OUTPUT_DIRECTORY}/bin)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})
endif()

# Elsewhere the tool stays in its build subtree; resource_path() looks for the resources beside the folder of the
# executable, so a link there finds them (icos.fif of the BEM setup, the helmet surfaces)
if(NOT WIN32 AND NOT EXISTS ${CMAKE_CURRENT_BINARY_DIR}/../resources)
    file(CREATE_LINK ${CMAKE_SOURCE_DIR}/resources ${CMAKE_CURRENT_BINARY_DIR}/../resources SYMBOLIC)
endif()

# Eigen3 must be found explicitly — the src/-level find_package result
# does not propagate into this subdirectory tree.
find_package(Eigen3 REQUIRED)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(QT_REQUIRED_COMPONENTS Core Gui Widgets)
find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS ${QT_REQUIRED_COMPONENTS})
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS ${QT_REQUIRED_COMPONENTS})

set(SOURCES
    main.cpp
    shot_runner.cpp
    shot_widget_mockup.cpp
    shot_capture.cpp
    fonts/doc_shots_fonts.qrc
)

set(HEADERS
    shot_runner.h
    shot_kinds.h
    shot_capture.h
)

if(${QT_VERSION_MAJOR} GREATER_EQUAL 6)
    qt_add_executable(${PROJECT_NAME} MANUAL_FINALIZATION ${SOURCES} ${HEADERS})
else()
    add_executable(${PROJECT_NAME} ${SOURCES} ${HEADERS})
endif()

set(QT_REQUIRED_COMPONENT_LIBS ${QT_REQUIRED_COMPONENTS})
list(TRANSFORM QT_REQUIRED_COMPONENT_LIBS PREPEND "Qt${QT_VERSION_MAJOR}::")

target_link_libraries(${PROJECT_NAME} PRIVATE
    ${QT_REQUIRED_COMPONENT_LIBS}
    mne_viz_qt
    mne_mri
    mne_io
    mne_base
    Eigen3::Eigen
)

# Every app core exports its own mainwindow.h; the new kinds include theirs by path from here.
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/src/apps)

# Optional kinds: each app can be switched off, and the manifest then fails with "Unknown shot kind".
target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_DOC_SHOTS_REPO_ROOT="${CMAKE_SOURCE_DIR}")

# The MNE Scan window on its acquisition service, started from the mne_scan built here
if(TARGET mne_scan_ui AND TARGET mne_scan)
    target_sources(${PROJECT_NAME} PRIVATE shot_mne_scan_window.cpp shot_mne_scan_window.h)
    target_link_libraries(${PROJECT_NAME} PRIVATE mne_scan_ui)
    add_dependencies(${PROJECT_NAME} mne_scan)
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        MNE_DOC_SHOTS_HAVE_SCAN
        MNE_DOC_SHOTS_SCAN_SERVICE="$<TARGET_FILE:mne_scan>")
endif()

# The MNE Analyze window, drawn without a host
if(TARGET mne_analyze_app)
    target_sources(${PROJECT_NAME} PRIVATE shot_mne_analyze_window.cpp shot_mne_analyze_window.h)
    target_link_libraries(${PROJECT_NAME} PRIVATE mne_analyze_app)
    target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_DOC_SHOTS_HAVE_ANALYZE)
endif()

# The MNE Inspect window, MNE Analyze's core and views with the profile of the quick viewer, drawn without a host
if(TARGET mne_inspect_profile)
    target_sources(${PROJECT_NAME} PRIVATE shot_mne_inspect_window.cpp shot_mne_inspect_window.h)
    target_link_libraries(${PROJECT_NAME} PRIVATE mne_inspect_profile)
    # The library's shots write their BIDS dataset with mne_raw_to_bids
    if(TARGET mne_raw_to_bids)
        add_dependencies(${PROJECT_NAME} mne_raw_to_bids)
        target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_DOC_SHOTS_TOOLS_DIR="$<TARGET_FILE_DIR:mne_raw_to_bids>")
    endif()
    target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_DOC_SHOTS_HAVE_INSPECT)
endif()

# The MNE Browse window on the shared application frame, drawn without a host
if(TARGET mne_browse_ui)
    target_sources(${PROJECT_NAME} PRIVATE shot_mne_browse_window.cpp shot_mne_browse_window.h)
    target_link_libraries(${PROJECT_NAME} PRIVATE mne_browse_ui)
    target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_DOC_SHOTS_HAVE_BROWSE MNE_DOC_SHOTS_BROWSE_DATA="${CMAKE_SOURCE_DIR}/resources/data")
endif()
# The MNE Anonymize window, drawn without a host
if(TARGET mne_anonymize_ui)
    target_sources(${PROJECT_NAME} PRIVATE shot_mne_anonymize_window.cpp shot_mne_anonymize_window.h)
    target_link_libraries(${PROJECT_NAME} PRIVATE mne_anonymize_ui)
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        MNE_DOC_SHOTS_HAVE_ANONYMIZE
        MNE_DOC_SHOTS_ANONYMIZE_REPO_ROOT="${CMAKE_SOURCE_DIR}")
endif()

# The MNE Digitize window, drawn without a host
if(TARGET mne_digitize_ui)
    target_sources(${PROJECT_NAME} PRIVATE shot_mne_digitize_window.cpp shot_mne_digitize_window.h)
    target_link_libraries(${PROJECT_NAME} PRIVATE mne_digitize_ui)
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        MNE_DOC_SHOTS_HAVE_DIGITIZE
        MNE_DOC_SHOTS_DIGITIZE_REPO_ROOT="${CMAKE_SOURCE_DIR}")
endif()

# MNE Launcher's window, drawn without a host on a local catalog of scripts/release/make_manifest.py demo
if(TARGET mne_launcher_ui)
    target_sources(${PROJECT_NAME} PRIVATE shot_mne_launcher_window.cpp shot_mne_launcher_window.h)
    target_link_libraries(${PROJECT_NAME} PRIVATE mne_launcher_ui)
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        MNE_DOC_SHOTS_HAVE_LAUNCHER
        MNE_DOC_SHOTS_LAUNCHER_REPO_ROOT="${CMAKE_SOURCE_DIR}")
endif()

# Match the runtime library used by src/ libraries (dynamic CRT on MSVC)
if(MSVC)
    set_target_properties(${PROJECT_NAME} PROPERTIES
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL"
    )
endif()

# Propagate code-coverage instrumentation so that gcov symbols from the
# libraries we link against (built with --coverage) can be resolved.
if(WITH_CODE_COV)
    target_compile_options(${PROJECT_NAME} PRIVATE --coverage)
    target_link_options(${PROJECT_NAME} PRIVATE --coverage)
endif()

set_target_properties(${PROJECT_NAME} PROPERTIES
    MACOSX_BUNDLE FALSE
    WIN32_EXECUTABLE FALSE
)

install(TARGETS ${PROJECT_NAME}
    BUNDLE DESTINATION . COMPONENT applications
    RUNTIME DESTINATION bin COMPONENT applications
    LIBRARY DESTINATION lib COMPONENT applications
)

if(QT_VERSION_MAJOR EQUAL 6)
    qt_finalize_executable(${PROJECT_NAME})
endif()

# Convenience target: rebuild every PNG referenced from the manual mdx pages.
# Usage:
#   cmake --build <build_dir> --target doc-shots
# The manifest lives at doc/website/screenshots/manifest.json; out_dir defaults
# to doc/website/static/img/manual/auto/ (relative to the manifest) and is
# kept out of git via doc/website/.gitignore.
set(_doc_shots_manifest "${CMAKE_SOURCE_DIR}/doc/website/screenshots/manifest.json")
set(_doc_shots_out      "${CMAKE_SOURCE_DIR}/doc/website/static/img/manual/auto")
add_custom_target(doc-shots
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_doc_shots_out}"
    COMMAND $<TARGET_FILE:${PROJECT_NAME}>
            "${_doc_shots_manifest}"
            --out "${_doc_shots_out}"
    DEPENDS ${PROJECT_NAME}
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
    COMMENT "Generating documentation screenshots via mne_doc_shots"
    USES_TERMINAL
    VERBATIM
)
