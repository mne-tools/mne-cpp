# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# The MNE Scan window (T4.4) headless: starts the service, walks the workflow on the sample replay, changes a node
# parameter from its generated panel, records, reviews, and drives the window through its control endpoint.
cmake_minimum_required(VERSION 3.14)
project(test_scan_window LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration
    TIMEOUT 900
    REQUIRES_TARGETS mne_scan mne_scan_ui)
if(MNE_TEST_SKIPPED)
    return()
endif()

set(SOURCES
    test_scan_window.cpp
)

add_executable(${PROJECT_NAME} ${SOURCES})

target_link_libraries(${PROJECT_NAME} PRIVATE
  mne_base
  mne_channels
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
  mne_pybridge
  mne_viz
  mne_scan_ui
)

# The window starts the service process
add_dependencies(${PROJECT_NAME} mne_scan)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

