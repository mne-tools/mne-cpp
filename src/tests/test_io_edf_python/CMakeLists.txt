# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_io_edf_python LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS unit parity
    TIMEOUT 120
    REQUIRES_DATA
        mne-cpp-test-data/EEG/test_reduced.edf)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_io_edf_python.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
  mne_base
  mne_core
  mne_io
  Eigen3::Eigen
)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_EDF_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
