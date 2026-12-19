# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Qt-free: every file of MNE-Python's testing data and sample data read through the readers MNE Inspect uses - the
# kind of each file, its content as the quick viewer opens it, the header of its library row and its preview - must
# read or give an error, never crash; the files MNE-Python reads read with its values (data/readers_oracle.json).
# CI links only MNE-sample-data, so the pass over MNE-testing-data runs where that is (MNE_DATA or ~/mne_data): a
# local and nightly check; run it under -fsanitize=address,undefined after a change of a reader.
cmake_minimum_required(VERSION 3.14)
project(test_inspect_readers LANGUAGES CXX)

enable_testing()

mne_add_test(${PROJECT_NAME}
    LABELS integration parity slow
    TIMEOUT 1800
    REQUIRES_TARGETS mne_inspect_library
    REQUIRES_DATA
        MNE-sample-data/MEG/sample/sample_audvis-ave.fif)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_inspect_readers.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_inspect_library)
target_compile_definitions(${PROJECT_NAME} PRIVATE DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
