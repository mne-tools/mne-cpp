# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# T4.5: mne_scan --headless averages the sample recording like sample_audvis-ave.fif (MNE-sample-data, skipped without it).
cmake_minimum_required(VERSION 3.14)
project(test_scan_headless LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration
    TIMEOUT 900
    REQUIRES_TARGETS mne_scan mne_scan_core)
if(MNE_TEST_SKIPPED)
    return()
endif()

set(SOURCES
    test_scan_headless.cpp
)

add_executable(${PROJECT_NAME} ${SOURCES})

target_link_libraries(${PROJECT_NAME} PRIVATE
  mne_base
  mne_core
  mne_io
  mne_scan_core
)

# The test starts the service process
add_dependencies(${PROJECT_NAME} mne_scan)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

