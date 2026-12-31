# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_tool_preproc_helpers LANGUAGES CXX)

if(WITH_CODE_COV)
  add_compile_options("--coverage" "-O1" "-g")
  add_link_options("--coverage")
endif()

set(SOURCES
    test_tool_preproc_helpers.cpp
)

add_executable(${PROJECT_NAME} ${SOURCES})

target_link_libraries(${PROJECT_NAME} PRIVATE
    mne_base
    mne_core
    mne_io
    Eigen3::Eigen
)

# The tool tests run the built preprocessing tools
foreach(CLI_TOOL IN ITEMS
    mne_add_to_meas_info
    mne_add_triggers
    mne_fix_mag_coil_types
    mne_change_baselines
    mne_compensate_data
    mne_cov2proj
    mne_create_comp_data
    mne_dacq_annotator
    mne_fix_stim14
    mne_insert_4D_comp
    mne_make_derivations
    mne_mark_bad_channels
    mne_process_raw
    mne_rename_channels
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

mne_add_test(${PROJECT_NAME}
    LABELS unit parity
    TIMEOUT 60
    WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})
