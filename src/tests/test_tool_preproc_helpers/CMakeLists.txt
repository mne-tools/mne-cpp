# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_tool_preproc_helpers LANGUAGES CXX)

set(CMAKE_AUTOMOC ON)

if(WITH_CODE_COV)
  add_compile_options("--coverage" "-O1" "-g")
  add_link_options("--coverage")
endif()

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Core Test)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Test)

set(SOURCES
    test_tool_preproc_helpers.cpp
)

if(${QT_VERSION_MAJOR} GREATER_EQUAL 6)
    qt_add_executable(${PROJECT_NAME} MANUAL_FINALIZATION ${SOURCES})
else()
    add_executable(${PROJECT_NAME} ${SOURCES})
endif()

target_link_libraries(${PROJECT_NAME} PRIVATE
    Qt${QT_VERSION_MAJOR}::Core
    Qt${QT_VERSION_MAJOR}::Test
    mne_io
    mne_mne
    mne_fwd
    mne_inv
    mne_base
    mne_math
    Eigen3::Eigen
)

# The tool tests run the built preprocessing tools
foreach(CLI_TOOL IN ITEMS
    mne_add_to_meas_info
    mne_change_baselines
    mne_compensate_data
    mne_create_comp_data
    mne_dacq_annotator
    mne_fix_stim14
    mne_make_derivations
    mne_process_raw
    mne_toggle_skips
)
    if(TARGET ${CLI_TOOL})
        add_dependencies(${PROJECT_NAME} ${CLI_TOOL})
    endif()
endforeach()

target_compile_definitions(${PROJECT_NAME} PRIVATE
    TOOL_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data"
    CTF_COMP_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../test_fwd_ctf_comp_python/data")

set_target_properties(${PROJECT_NAME} PROPERTIES
    WIN32_EXECUTABLE FALSE
    MACOSX_BUNDLE FALSE
)

if(QT_VERSION_MAJOR EQUAL 6)
    qt_finalize_executable(${PROJECT_NAME})
endif()

mne_add_test(${PROJECT_NAME}
    LABELS unit parity
    TIMEOUT 60
    WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})
