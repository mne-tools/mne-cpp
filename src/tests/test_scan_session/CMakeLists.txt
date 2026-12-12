# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Tests the MNE Scan 3.0 core and its service process (mne_scan --headless --control).
cmake_minimum_required(VERSION 3.14)
project(test_scan_session LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS unit
    TIMEOUT 600
    REQUIRES_TARGETS mne_scan mne_scan_core)
if(MNE_TEST_SKIPPED)
    return()
endif()

set(SOURCES
    test_scan_session.cpp
)

add_executable(${PROJECT_NAME} ${SOURCES})

target_link_libraries(${PROJECT_NAME} PRIVATE
  mne_acq
  mne_base
  mne_connectivity
  mne_core
  mne_dsp
  mne_engine
  mne_fs
  mne_fwd
  mne_inv
  mne_io
  mne_ml
  mne_mna
  mne_mri
  mne_network
  mne_pybridge
  mne_scan_core
)

# The test starts the service process
add_dependencies(${PROJECT_NAME} mne_scan)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

