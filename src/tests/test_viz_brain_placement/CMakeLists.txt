# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_viz_brain_placement LANGUAGES CXX)

add_executable(${PROJECT_NAME} test_viz_brain_placement.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
  mne_viz
  mne_inv
  mne_fs
  mne_base
)

if(DEFINED MNE_TEST_DATA_DIR)
  set(_placement_data_root "${MNE_TEST_DATA_DIR}")
else()
  set(_placement_data_root "${CMAKE_SOURCE_DIR}/resources/data")
endif()
target_compile_definitions(${PROJECT_NAME} PRIVATE DATA_ROOT="${_placement_data_root}")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration
    TIMEOUT 300
    REQUIRES_DATA
        mne-cpp-test-data/subjects/sample/surf/lh.white
        mne-cpp-test-data/subjects/sample/surf/rh.white
        mne-cpp-test-data/subjects/sample/label/lh.aparc.annot
        mne-cpp-test-data/subjects/sample/label/rh.aparc.annot)
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
