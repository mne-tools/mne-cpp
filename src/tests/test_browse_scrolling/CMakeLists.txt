# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Qt-free: MNE Browse moving through the MNE sample data as a person does (a jump through the overview bar, the wheel,
# the scroll bar, pages, a drag end to end), with the time the window's thread spends per frame
cmake_minimum_required(VERSION 3.14)
project(test_browse_scrolling LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration
    TIMEOUT 900
    REQUIRES_TARGETS mne_browse_ui
    REQUIRES_DATA
        MNE-sample-data/MEG/sample/sample_audvis_raw.fif)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_browse_scrolling.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_browse_ui)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
