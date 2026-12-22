# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_engine_api LANGUAGES CXX)

set(SOURCES test_engine_api.cpp)

add_executable(${PROJECT_NAME} ${SOURCES})

set(MNE_LIBS_REQUIRED
  mne_base
  mne_connectivity
  mne_core
  mne_dsp
  mne_engine
  mne_acq_fiff
  mne_fs
  mne_fwd
  mne_inv
  mne_io
  mne_ml
  mne_mna
  mne_mri
  mne_pybridge
)

target_link_libraries(${PROJECT_NAME} PRIVATE
 ${MNE_LIBS_REQUIRED} Eigen3::Eigen)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration
    TIMEOUT 300
    REQUIRES_DATA
        mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif
        mne-cpp-test-data/MEG/sample/test_hpiFit_raw.fif
        mne-cpp-test-data/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif)
