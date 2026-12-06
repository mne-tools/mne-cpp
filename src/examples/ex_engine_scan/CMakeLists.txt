# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(ex_engine_scan LANGUAGES CXX)

add_executable(${PROJECT_NAME} main.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
  mne_engine
  mne_io
  mne_core
  mne_mna
  mne_base
  mne_viz
  Eigen3::Eigen
)

# The setup in the source tree, when the resources next to the executable do not have it
target_compile_definitions(${PROJECT_NAME} PRIVATE EX_ENGINE_SCAN_SETUP="${CMAKE_SOURCE_DIR}/resources/examples/scan/inverse_dspm.mna")

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

if(BUILD_TESTS)
    mne_add_test(${PROJECT_NAME} LABELS example integration TIMEOUT 600
        REQUIRES_DATA
            mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif
            mne-cpp-test-data/MEG/sample/test_hpiFit_raw.fif
            mne-cpp-test-data/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif
            mne-cpp-test-data/subjects/sample/bem/sample-5120-bem.fif)
endif()
