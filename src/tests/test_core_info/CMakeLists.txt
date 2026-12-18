# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_core_info LANGUAGES CXX)

set(SOURCES test_core_info.cpp)

add_executable(${PROJECT_NAME} ${SOURCES})

set(MNE_LIBS_REQUIRED
  mne_base
  mne_core
  mne_io
)

target_link_libraries(${PROJECT_NAME} PRIVATE
 ${MNE_LIBS_REQUIRED} Eigen3::Eigen)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

# Register with CTest
enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 60
    REQUIRES_DATA
        mne-cpp-test-data/MEG/sample)
target_compile_definitions(${PROJECT_NAME} PRIVATE INFO_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
