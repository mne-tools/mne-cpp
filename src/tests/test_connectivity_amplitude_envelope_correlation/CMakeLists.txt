# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_connectivity_amplitude_envelope_correlation LANGUAGES CXX)

set(SOURCES test_connectivity_amplitude_envelope_correlation.cpp)

add_executable(${PROJECT_NAME} ${SOURCES})

target_link_libraries(${PROJECT_NAME} PRIVATE
    mne_base
    mne_connectivity
    mne_core
    Eigen3::Eigen
)

set_target_properties(${PROJECT_NAME} PROPERTIES
    FOLDER "tests"
)

# Register with CTest
enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS unit parity
    TIMEOUT 60)

target_compile_definitions(${PROJECT_NAME} PRIVATE DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
