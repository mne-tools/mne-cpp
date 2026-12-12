# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# T22.1: the window of MNE Anonymize, the command line mne_anonymize and an agent's MCP session through mne_mcp write
# byte-identical files. In UTC, so a shifted measurement date keeps its time of day on every machine.
cmake_minimum_required(VERSION 3.14)
project(test_anonymize_paths LANGUAGES CXX)

mne_add_test(${PROJECT_NAME}
    LABELS integration
    TIMEOUT 900
    ENVIRONMENT TZ=UTC
    REQUIRES_TARGETS mne_anonymize mne_anonymize_gui mne_mcp
    REQUIRES_DATA
        mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_anonymize_paths.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
    mne_base
    mne_channels
    mne_connectivity
    mne_core
    mne_dsp
    mne_engine
    mne_fs
    mne_fwd
    mne_inv
    mne_io
    mne_ml
    mne_mna
    mne_mri
    mne_pybridge
    mne_viz
    mne_anonymize_ui)
target_compile_definitions(${PROJECT_NAME} PRIVATE ANONYMIZE_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../test_mne_anonymize/data")
# The test runs the command line, the gateway and, through it, the window headless
add_dependencies(${PROJECT_NAME} mne_anonymize mne_anonymize_gui mne_mcp)

set_target_properties(${PROJECT_NAME} PROPERTIES
    WIN32_EXECUTABLE FALSE
    MACOSX_BUNDLE FALSE)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

