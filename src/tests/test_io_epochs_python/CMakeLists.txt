# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_io_epochs_python LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS unit parity
    TIMEOUT 120)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_io_epochs_python.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_io mne_core mne_base Eigen3::Eigen)
target_compile_definitions(${PROJECT_NAME} PRIVATE EPOCHS_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data" MNE_TEST_DATA_ROOT="${CMAKE_SOURCE_DIR}/resources/data/mne-cpp-test-data")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
