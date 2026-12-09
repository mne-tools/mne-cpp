# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(ex_viz_workbench LANGUAGES CXX)

# The workbench of MNE Scan and MNE Analyze, drawn by mne_viz alone: headless (PNG mockups) or in SDL windows
add_executable(${PROJECT_NAME} main.cpp mockups.cpp mockups.h)

# The windows of --backend qt|sdl through the examples' window hosts; SDL directly only for the offscreen GPU bench
target_link_libraries(${PROJECT_NAME} PRIVATE
  ex_brain_scene_window
  mne_viz
  mne_mri
  mne_io
  mne_base
)

# The sample data lie in resources/data of the source tree
target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../..")

if(TARGET mne_viz_sdl)
  target_link_libraries(${PROJECT_NAME} PRIVATE mne_viz_sdl)
  target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_WORKBENCH_SDL)
endif()

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

if(BUILD_TESTS)
    mne_add_test(${PROJECT_NAME} COMMAND $<TARGET_FILE:${PROJECT_NAME}> LABELS example unit TIMEOUT 300)
    mne_add_test(${PROJECT_NAME}_qt COMMAND $<TARGET_FILE:${PROJECT_NAME}> --qt --frames 5 ENVIRONMENT QT_QPA_PLATFORM=offscreen
                 LABELS example unit TIMEOUT 300 REQUIRES_TARGETS mne_viz_qt)
    mne_add_test(${PROJECT_NAME}_qt_host COMMAND $<TARGET_FILE:${PROJECT_NAME}> --qt-host --detach hpi --frames 5
                 ENVIRONMENT QT_QPA_PLATFORM=offscreen LABELS example unit TIMEOUT 300 REQUIRES_TARGETS mne_viz_qt)
    mne_add_test(${PROJECT_NAME}_window COMMAND $<TARGET_FILE:${PROJECT_NAME}> --window --frames 5 ENVIRONMENT SDL_VIDEODRIVER=dummy
                 LABELS example unit TIMEOUT 300 REQUIRES_TARGETS mne_viz_sdl)
    mne_add_test(${PROJECT_NAME}_detach COMMAND $<TARGET_FILE:${PROJECT_NAME}> --backend sdl --detach hpi --frames 5
                 ENVIRONMENT SDL_VIDEODRIVER=dummy LABELS example unit TIMEOUT 300 REQUIRES_TARGETS mne_viz_sdl)
endif()
