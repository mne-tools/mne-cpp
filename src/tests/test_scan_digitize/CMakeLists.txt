# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# The Digitize step of MNE Scan (T25.3, D59): the cHPI recording of the test data replayed, its head digitized by the
# simulated digitizer, the head position fitted with the digitized coils and a recording made; MNE-Python 1.11
# (mne.io.read_raw_fif, mne.channels.read_dig_fif) reads its points equal to the -dig.fif saved beside it.
cmake_minimum_required(VERSION 3.14)
project(test_scan_digitize LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 600
    REQUIRES_TARGETS mne_scan_core
    REQUIRES_DATA
        mne-cpp-test-data/MEG/sample/test_hpiFit_raw.fif)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_scan_digitize.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_scan_core mne_acq_fiff mne_io mne_core mne_base Eigen3::Eigen)
target_compile_definitions(${PROJECT_NAME} PRIVATE CHECK_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/check_scan_digitization.py")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
