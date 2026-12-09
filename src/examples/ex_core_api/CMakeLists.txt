# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(ex_core_api LANGUAGES CXX)

add_executable(${PROJECT_NAME} main.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
  mne_io
  mne_channels
  mne_viz
  Eigen3::Eigen
)

target_compile_definitions(${PROJECT_NAME} PRIVATE
    MNE_TALAIRACH_XFM="${CMAKE_CURRENT_SOURCE_DIR}/../../tests/test_fiff_core_python/data/sample-talairach.xfm")

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

if(BUILD_TESTS)
    mne_add_test(${PROJECT_NAME} LABELS example integration TIMEOUT 120
        REQUIRES_DATA mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif)
endif()
