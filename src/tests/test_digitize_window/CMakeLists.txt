# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Qt-free: the window of MNE Digitize without a toolkit - welcome screen, the simulated digitizer, steps, undo and redo
# of points, the chrome, the views and the head in 3-D, the session document and the screenshots of ui.screenshot
# (written to MNE_CPP_FIGURE_DIR when it is set); and the executable mne_digitize - its registry, headless, and its
# window in Qt and in SDL for a few frames
cmake_minimum_required(VERSION 3.14)
project(test_digitize_window LANGUAGES CXX)

enable_testing()
mne_add_test(mne_digitize_registry COMMAND $<TARGET_FILE:mne_digitize> --registry-json LABELS unit TIMEOUT 120 REQUIRES_TARGETS mne_digitize)
mne_add_test(mne_digitize_headless COMMAND $<TARGET_FILE:mne_digitize> --headless --control --frames 20 LABELS unit TIMEOUT 120 REQUIRES_TARGETS mne_digitize)
mne_add_test(mne_digitize_qt COMMAND $<TARGET_FILE:mne_digitize> --backend qt --frames 5 ENVIRONMENT QT_QPA_PLATFORM=offscreen
             LABELS unit TIMEOUT 120 REQUIRES_TARGETS mne_digitize mne_viz_qt)
mne_add_test(mne_digitize_sdl COMMAND $<TARGET_FILE:mne_digitize> --backend sdl --frames 5 ENVIRONMENT SDL_VIDEODRIVER=dummy
             LABELS unit TIMEOUT 120 REQUIRES_TARGETS mne_digitize mne_viz_sdl)

mne_add_test(${PROJECT_NAME}
    LABELS integration
    TIMEOUT 300
    REQUIRES_TARGETS mne_digitize_ui)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_digitize_window.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_digitize_ui)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
