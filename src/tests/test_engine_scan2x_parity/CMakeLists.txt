# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# The engine nodes that replace the MNE Scan 2.x processing plugins against the plugins' reference outputs (T4.2);
# Qt-free, on the replays of src/tests/test_scan2x_references
cmake_minimum_required(VERSION 3.14)
project(test_engine_scan2x_parity LANGUAGES CXX)

add_executable(${PROJECT_NAME} test_engine_scan2x_parity.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_engine mne_io mne_core mne_base Eigen3::Eigen)
target_compile_definitions(${PROJECT_NAME} PRIVATE
    SCAN2X_REFERENCE_DIR="${CMAKE_SOURCE_DIR}/src/tests/test_scan2x_references/data"
    SCAN2X_DATA_DIR="${CMAKE_SOURCE_DIR}/resources/data")

set_target_properties(${PROJECT_NAME} PROPERTIES WIN32_EXECUTABLE FALSE MACOSX_BUNDLE FALSE)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 900
    REQUIRES_DATA
        MNE-sample-data/MEG/sample/sample_audvis_raw.fif
        MNE-sample-data/MEG/sample/sample_audvis-meg-oct-6-fwd.fif
        mne-cpp-test-data/MEG/sample/test_hpiFit_raw.fif)
