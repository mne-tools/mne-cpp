# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(ex_plot_widgets LANGUAGES CXX)

# Toolkit-free; --show qt|sdl opens the charts through ex_brain_scene_window in the backends that are built
add_executable(${PROJECT_NAME} main.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
  ex_brain_scene_window
  mne_viz
  mne_dsp
  Eigen3::Eigen
)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

if(BUILD_TESTS)
    mne_add_test(${PROJECT_NAME} LABELS example unit TIMEOUT 120)
    mne_add_test(${PROJECT_NAME}_sdl COMMAND $<TARGET_FILE:${PROJECT_NAME}> --show sdl --frames 3 ENVIRONMENT SDL_VIDEODRIVER=dummy
                 LABELS example unit TIMEOUT 120 REQUIRES_TARGETS mne_viz_sdl)
    mne_add_test(${PROJECT_NAME}_qt COMMAND $<TARGET_FILE:${PROJECT_NAME}> --show qt --frames 3 ENVIRONMENT QT_QPA_PLATFORM=offscreen
                 LABELS example unit TIMEOUT 120 REQUIRES_TARGETS mne_viz_qt)
endif()
