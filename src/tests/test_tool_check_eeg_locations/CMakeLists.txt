# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_tool_check_eeg_locations LANGUAGES CXX)

set(SOURCES test_tool_check_eeg_locations.cpp)

add_executable(${PROJECT_NAME} ${SOURCES})

target_link_libraries(${PROJECT_NAME} PRIVATE
    mne_base
    mne_core
    mne_io
    Eigen3::Eigen)

if(TARGET mne_check_eeg_locations)
    add_dependencies(${PROJECT_NAME} mne_check_eeg_locations)
endif()

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration
    TIMEOUT 120
    REQUIRES_DATA
        mne-cpp-test-data/MEG/sample)
