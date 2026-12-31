# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Qt-free: the core of MNE Browse and its browse.* commands in process - the processing against closed forms, the files
# it writes and reads, undo and redo, the session document, and on the MNE sample data the events, filter, projectors,
# averages and covariances against MNE-Python (data/browse_oracle.json)
cmake_minimum_required(VERSION 3.14)
project(test_browse_core LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 900
    REQUIRES_TARGETS mne_browse_ui
    REQUIRES_DATA
        mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif
        MNE-sample-data/MEG/sample/sample_audvis_raw.fif)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_browse_core.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_browse_ui mne_math)
target_compile_definitions(${PROJECT_NAME} PRIVATE DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data"
    ANNOTATIONS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../test_io_annotations_python/data")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
