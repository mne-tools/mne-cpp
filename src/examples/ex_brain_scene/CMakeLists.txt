# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(ex_brain_scene LANGUAGES CXX)

# The checks are toolkit-free; --show qt|sdl opens MNE Inspect's multimodal scene in the backends that are built.
# ex_brain_scene_window makes the window host of either backend (viz::WorkbenchHost), one source file per backend (or
# one that reports it missing), for this and the other examples with a window: the examples link no toolkit, only this
# library links the backends.
set(WINDOW_SOURCES brain_scene_window.h brain_scene_window.cpp)
if(TARGET mne_viz_qt)
    list(APPEND WINDOW_SOURCES brain_scene_window_qt.cpp)
else()
    list(APPEND WINDOW_SOURCES brain_scene_window_qt_unavailable.cpp)
endif()
if(TARGET mne_viz_sdl)
    list(APPEND WINDOW_SOURCES brain_scene_window_sdl.cpp)
else()
    list(APPEND WINDOW_SOURCES brain_scene_window_sdl_unavailable.cpp)
endif()
add_library(ex_brain_scene_window STATIC ${WINDOW_SOURCES})
target_include_directories(ex_brain_scene_window PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ex_brain_scene_window PUBLIC mne_viz)
if(TARGET mne_viz_qt)
    target_link_libraries(ex_brain_scene_window PRIVATE mne_viz_qt)
endif()
if(TARGET mne_viz_sdl)
    target_link_libraries(ex_brain_scene_window PRIVATE mne_viz_sdl)
endif()
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(ex_brain_scene_window PRIVATE STATICBUILD)
endif()

# An example with a window: an executable that links the window hosts. The example itself names no toolkit; in
# WebAssembly the window is Qt's, so the executable is made as a Qt application there (loader page, embind, memory).
function(add_window_example target)
    if(WASM AND TARGET mne_viz_qt)
        qt_add_executable(${target} ${ARGN})
    else()
        add_executable(${target} ${ARGN})
    endif()
    target_link_libraries(${target} PRIVATE ex_brain_scene_window)
endfunction()

# In WebAssembly only the window library is built, for the Qt examples that use it (made with qt_add_executable there)
if(WASM)
    return()
endif()

add_executable(${PROJECT_NAME} main.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
  ex_brain_scene_window
  mne_viz
  mne_mri
  mne_channels
  mne_inv
  mne_connectivity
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
    mne_add_test(${PROJECT_NAME}_sdl COMMAND $<TARGET_FILE:${PROJECT_NAME}> --show sdl --frames 5 ENVIRONMENT SDL_VIDEODRIVER=dummy
                 LABELS example unit TIMEOUT 120 REQUIRES_TARGETS mne_viz_sdl)
    mne_add_test(${PROJECT_NAME}_qt COMMAND $<TARGET_FILE:${PROJECT_NAME}> --show qt --frames 5 ENVIRONMENT QT_QPA_PLATFORM=offscreen
                 LABELS example unit TIMEOUT 120 REQUIRES_TARGETS mne_viz_qt)
endif()
