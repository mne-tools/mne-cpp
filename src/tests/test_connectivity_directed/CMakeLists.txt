# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_connectivity_directed LANGUAGES CXX)

add_executable(${PROJECT_NAME} test_connectivity_directed.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
  mne_base
  mne_math
  mne_connectivity
  Eigen3::Eigen)
target_compile_definitions(${PROJECT_NAME} PRIVATE DIRECTED_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS unit parity
    TIMEOUT 120)
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
