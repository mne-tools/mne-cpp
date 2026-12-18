# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(ex_viz_sdl LANGUAGES CXX)

# A second host for the trace view: the SDL3 backend mne_viz_sdl instead of Qt; SDL itself only through it

add_executable(${PROJECT_NAME} main.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
  mne_viz_sdl
  mne_viz
  mne_dsp
  mne_base
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

# In the browser: ex_viz_sdl.html, the raw-data browser with ?arg=--browser
mne_add_browser_page(${PROJECT_NAME}
    TITLE "MNE-CPP trace view"
    DESCRIPTION "The trace view of mne_viz drawn by its software renderer into the canvas, without Qt"
    RESOURCES general/selectionGroups general/2DLayouts)

# Runs without a display on SDL's dummy video driver
if(BUILD_TESTS)
    mne_add_test(${PROJECT_NAME} COMMAND $<TARGET_FILE:${PROJECT_NAME}> --frames 5 ENVIRONMENT SDL_VIDEODRIVER=dummy
                 LABELS example unit TIMEOUT 120)
    mne_add_test(${PROJECT_NAME}_panel COMMAND $<TARGET_FILE:${PROJECT_NAME}> --panel projectors --frames 5
                 ENVIRONMENT SDL_VIDEODRIVER=dummy LABELS example unit TIMEOUT 120)
    mne_add_test(${PROJECT_NAME}_figure COMMAND $<TARGET_FILE:${PROJECT_NAME}> --panel average --frames 5
                 ENVIRONMENT SDL_VIDEODRIVER=dummy LABELS example unit TIMEOUT 120)
    mne_add_test(${PROJECT_NAME}_spectrum COMMAND $<TARGET_FILE:${PROJECT_NAME}> --panel spectrum --frames 5
                 ENVIRONMENT SDL_VIDEODRIVER=dummy LABELS example unit TIMEOUT 120)
    mne_add_test(${PROJECT_NAME}_browser COMMAND $<TARGET_FILE:${PROJECT_NAME}> --browser --frames 5
                 ENVIRONMENT SDL_VIDEODRIVER=dummy LABELS example unit TIMEOUT 120)
    mne_add_test(${PROJECT_NAME}_channels COMMAND $<TARGET_FILE:${PROJECT_NAME}> --panel channels --frames 5
                 ENVIRONMENT SDL_VIDEODRIVER=dummy LABELS example unit TIMEOUT 120)
    # The gallery's run: the views drawn offscreen as figures, without a window
    mne_add_test(${PROJECT_NAME}_figures COMMAND $<TARGET_FILE:${PROJECT_NAME}>
                 ENVIRONMENT MNE_CPP_FIGURE_DIR=${CMAKE_CURRENT_BINARY_DIR}/figures LABELS example unit TIMEOUT 120)
endif()
