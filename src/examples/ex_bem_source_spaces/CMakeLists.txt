# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(ex_bem_source_spaces LANGUAGES CXX)

add_executable(${PROJECT_NAME} main.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
  mne_fwd
  mne_inv
  mne_channels
  mne_io
  mne_base
  mne_fs
  mne_mri
  mne_viz
  Eigen3::Eigen
)

target_compile_definitions(${PROJECT_NAME} PRIVATE
    MNE_CTF_FILE="${CMAKE_CURRENT_SOURCE_DIR}/../../tests/test_fwd_ctf_comp_python/data/ctf_grade3_raw.fif"
    MNE_SSS_FILE="${CMAKE_CURRENT_SOURCE_DIR}/../../tests/test_fiff_raw_formats_python/data/raw_sss_raw.fif"
    MNE_MORPH_SUBJECTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../tests/test_fwd_source_space_ops_python/data/morph-subjects")

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

if(BUILD_TESTS)
    mne_add_test(${PROJECT_NAME} LABELS example integration TIMEOUT 120
        REQUIRES_DATA mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif)
endif()
