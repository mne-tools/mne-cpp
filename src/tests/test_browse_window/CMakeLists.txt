# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Qt-free: the window of MNE Browse without a toolkit - welcome screen, the MNE sample data, steps, rail, tiles,
# inspector, themes and the screenshots of ui.screenshot (written to MNE_CPP_FIGURE_DIR when it is set)
cmake_minimum_required(VERSION 3.14)
project(test_browse_window LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 900
    REQUIRES_TARGETS mne_browse_ui
    REQUIRES_DATA
        MNE-sample-data/MEG/sample/sample_audvis_raw.fif)

# The same flows on a global thread pool of one and of two workers, as on a machine with that few cores: the samples,
# the overview and the filter computed in the background must not wait for one another there either
mne_add_test(test_browse_window_one_thread
    LABELS integration
    TIMEOUT 600
    COMMAND ${PROJECT_NAME}
    ENVIRONMENT MNE_CPP_THREADS=1
    REQUIRES_TARGETS mne_browse_ui
    REQUIRES_DATA
        MNE-sample-data/MEG/sample/sample_audvis_raw.fif)
mne_add_test(test_browse_window_two_threads
    LABELS integration
    TIMEOUT 600
    COMMAND ${PROJECT_NAME}
    ENVIRONMENT MNE_CPP_THREADS=2
    REQUIRES_TARGETS mne_browse_ui
    REQUIRES_DATA
        MNE-sample-data/MEG/sample/sample_audvis_raw.fif)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_browse_window.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_browse_ui)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
