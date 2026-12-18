# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(ex_acq_devices LANGUAGES CXX)

add_executable(${PROJECT_NAME} main.cpp)

# The window through the examples' window hosts (--backend qt|sdl)
target_link_libraries(${PROJECT_NAME} PRIVATE
  ex_brain_scene_window
  mne_acq
  mne_acq_fiff
  mne_base
  mne_io
  mne_network
  mne_viz
  Eigen3::Eigen
)

set_target_properties(${PROJECT_NAME} PROPERTIES MACOSX_BUNDLE FALSE WIN32_EXECUTABLE FALSE)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

if(BUILD_TESTS)
    mne_add_test(${PROJECT_NAME} LABELS example integration TIMEOUT 120 COMMAND ${PROJECT_NAME} --source "eego://?simulate=1&reference=8&bipolar=0" --record 2
                 --backend qt ENVIRONMENT QT_QPA_PLATFORM=offscreen REQUIRES_TARGETS mne_viz_qt)
    mne_add_test(${PROJECT_NAME}_sdl LABELS example integration TIMEOUT 120 COMMAND ${PROJECT_NAME} --source "eego://?simulate=1&reference=8&bipolar=0" --record 2
                 --backend sdl ENVIRONMENT SDL_VIDEODRIVER=dummy REQUIRES_TARGETS mne_viz_sdl)
    mne_add_test(${PROJECT_NAME}_modalities LABELS example integration TIMEOUT 60 COMMAND ${PROJECT_NAME} --modalities)
    mne_add_test(${PROJECT_NAME}_brainflow LABELS example integration TIMEOUT 60 COMMAND ${PROJECT_NAME} --brainflow)
endif()
