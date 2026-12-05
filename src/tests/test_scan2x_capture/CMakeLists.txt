# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_scan2x_capture LANGUAGES CXX)

set(CMAKE_AUTOMOC ON)

set(QT_REQUIRED_COMPONENTS Core Test Widgets)
find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS ${QT_REQUIRED_COMPONENTS})
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS ${QT_REQUIRED_COMPONENTS})

set(SCAN_PLUGINS scan_averaging scan_covariance scan_hpi scan_neuronalconnectivity scan_noisereduction scan_rtclustmne scan_rtfwd scan_writetofile)

# MNE_SCAN2X_CAPTURE=<dir> writes the references instead of comparing with them
enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration gui parity slow
    TIMEOUT 1800
    REQUIRES_DATA
        mne-cpp-test-data/MEG/sample
    REQUIRES_TARGETS ${SCAN_PLUGINS})
if(MNE_TEST_SKIPPED)
    return()
endif()

# hpi.h and writetofile.h cannot share a translation unit, so the writetofile capture has its own
set(SOURCES
    test_scan2x_capture.cpp
    capture_recording.cpp
    capture_support.h
)

if(${QT_VERSION_MAJOR} GREATER_EQUAL 6)
    qt_add_executable(${PROJECT_NAME} MANUAL_FINALIZATION ${SOURCES})
else()
    add_executable(${PROJECT_NAME} ${SOURCES})
endif()

list(TRANSFORM QT_REQUIRED_COMPONENTS PREPEND "Qt${QT_VERSION_MAJOR}::")

target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/apps/mne_scan/plugins
)

target_compile_definitions(${PROJECT_NAME} PRIVATE
    SCAN2X_REFERENCE_DIR="${CMAKE_SOURCE_DIR}/src/tests/data/scan2x_references")

target_link_libraries(${PROJECT_NAME} PRIVATE
    ${QT_REQUIRED_COMPONENTS}
    ${SCAN_PLUGINS}
    scShared
    scMeas
    mne_engine
    mne_connectivity
    mne_inv
    mne_fwd
    mne_viz
    mne_viz_qt
    mne_io
    mne_core
    mne_base
    Eigen3::Eigen
)

set_target_properties(${PROJECT_NAME} PROPERTIES
    WIN32_EXECUTABLE FALSE
    MACOSX_BUNDLE FALSE
)

if(QT_VERSION_MAJOR EQUAL 6)
    qt_finalize_executable(${PROJECT_NAME})
endif()

foreach(plugin IN LISTS SCAN_PLUGINS)
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:${plugin}> $<TARGET_FILE_DIR:${PROJECT_NAME}>)
endforeach()

if(APPLE)
    set_target_properties(${PROJECT_NAME} PROPERTIES
        INSTALL_RPATH "@executable_path/../lib;@executable_path")
    set_tests_properties(${PROJECT_NAME} PROPERTIES ENVIRONMENT
        "DYLD_LIBRARY_PATH=$<TARGET_FILE_DIR:scShared>:$<TARGET_FILE_DIR:${PROJECT_NAME}>;QT_QPA_PLATFORM=offscreen")
elseif(UNIX)
    set_target_properties(${PROJECT_NAME} PROPERTIES
        INSTALL_RPATH "\$ORIGIN/../lib:\$ORIGIN")
    set_tests_properties(${PROJECT_NAME} PROPERTIES ENVIRONMENT
        "LD_LIBRARY_PATH=$<TARGET_FILE_DIR:scShared>:$<TARGET_FILE_DIR:${PROJECT_NAME}>;QT_QPA_PLATFORM=offscreen")
else()
    set_tests_properties(${PROJECT_NAME} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
