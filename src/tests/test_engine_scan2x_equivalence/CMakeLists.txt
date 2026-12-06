# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# The engine nodes that replace the MNE Scan 2.x processing plugins against the plugins' reference outputs (T4.2);
# Qt-free, on the replays of src/tests/test_scan2x_references
cmake_minimum_required(VERSION 3.14)
project(test_engine_scan2x_equivalence LANGUAGES CXX)

add_executable(${PROJECT_NAME} test_engine_scan2x_equivalence.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_engine mne_io mne_core mne_base Eigen3::Eigen)
target_compile_definitions(${PROJECT_NAME} PRIVATE
    SCAN2X_REFERENCE_DIR="${CMAKE_SOURCE_DIR}/src/tests/test_scan2x_references/data"
    SCAN2X_DATA_DIR="${CMAKE_SOURCE_DIR}/resources/data")

set_target_properties(${PROJECT_NAME} PROPERTIES WIN32_EXECUTABLE FALSE MACOSX_BUNDLE FALSE)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

# One process per group of plugins: each stays below 1 GB (the forward solver alone needs about 0.6 GB).
# MNE-sample-data is not a REQUIRES_DATA path: CI keeps it where MNE-Python does (~/mne_data), which the test
# finds itself and reports as skipped when it is missing.
mne_add_test(test_engine_scan2x_equivalence
    LABELS integration
    TIMEOUT 600
    REQUIRES_DATA mne-cpp-test-data/MEG/sample/test_hpiFit_raw.fif)
mne_add_test(test_engine_scan2x_equivalence_inverse
    COMMAND ${PROJECT_NAME} rtclustmne
    LABELS integration
    TIMEOUT 600
    REQUIRES_DATA mne-cpp-test-data/MEG/sample/test_hpiFit_raw.fif)
mne_add_test(test_engine_scan2x_equivalence_forward
    COMMAND ${PROJECT_NAME} rtfwd
    LABELS integration
    TIMEOUT 900
    REQUIRES_DATA mne-cpp-test-data/MEG/sample/test_hpiFit_raw.fif)
set_tests_properties(test_engine_scan2x_equivalence test_engine_scan2x_equivalence_inverse
    test_engine_scan2x_equivalence_forward PROPERTIES SKIP_REGULAR_EXPRESSION "MNE_TEST_SKIPPED:")
