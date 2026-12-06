# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Tests mne_mcp, the MCP gateway, over stdio: against fake applications and against the MNE Scan service.
cmake_minimum_required(VERSION 3.14)
project(test_mne_mcp LANGUAGES CXX)

set(CMAKE_AUTOMOC ON)

set(QT_REQUIRED_COMPONENTS Core Test)
find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS ${QT_REQUIRED_COMPONENTS})
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS ${QT_REQUIRED_COMPONENTS})

mne_add_test(${PROJECT_NAME}
    LABELS integration
    TIMEOUT 600
    REQUIRES_TARGETS mne_mcp)
if(MNE_TEST_SKIPPED)
    return()
endif()

if(${QT_VERSION_MAJOR} GREATER_EQUAL 6)
    qt_add_executable(${PROJECT_NAME} MANUAL_FINALIZATION test_mne_mcp.cpp)
else()
    add_executable(${PROJECT_NAME} test_mne_mcp.cpp)
endif()

target_link_libraries(${PROJECT_NAME} PRIVATE
    Qt${QT_VERSION_MAJOR}::Core
    Qt${QT_VERSION_MAJOR}::Test
    mne_engine
    mne_io
    mne_core
    mne_base)

# The test runs the gateway and, for the agent session, the MNE Scan service
add_dependencies(${PROJECT_NAME} mne_mcp)
if(TARGET mne_scan)
    add_dependencies(${PROJECT_NAME} mne_scan)
endif()

set_target_properties(${PROJECT_NAME} PROPERTIES
    WIN32_EXECUTABLE FALSE
    MACOSX_BUNDLE FALSE)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

if(QT_VERSION_MAJOR EQUAL 6)
    qt_finalize_executable(${PROJECT_NAME})
endif()
