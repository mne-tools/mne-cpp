# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Tests what agents may do in MNE Scan (D67): the precedence of the grants, recording below the operator's folder with
# the disk checked, stimulation protocols confirmed with limits, and the operator's commands refused to agents.
cmake_minimum_required(VERSION 3.14)
project(test_scan_agents LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS unit
    TIMEOUT 300
    REQUIRES_TARGETS mne_scan_core)
if(MNE_TEST_SKIPPED)
    return()
endif()

set(SOURCES
    test_scan_agents.cpp
)

add_executable(${PROJECT_NAME} ${SOURCES})

target_link_libraries(${PROJECT_NAME} PRIVATE
  mne_acq
  mne_base
  mne_core
  mne_engine
  mne_io
  mne_mna
  mne_scan_core
)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)
