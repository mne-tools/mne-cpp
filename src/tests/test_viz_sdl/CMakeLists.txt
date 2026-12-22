# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_viz_sdl LANGUAGES CXX)

enable_testing()
# Registered in every configuration, so the inventory sees it; skipped where mne_viz_sdl is not built
mne_add_test(${PROJECT_NAME}
    ENVIRONMENT SDL_VIDEODRIVER=dummy
    LABELS unit
    TIMEOUT 120
    REQUIRES_TARGETS mne_viz_sdl)
# Skips itself where SDL finds no GPU device (no display, no Vulkan driver)
mne_add_test(${PROJECT_NAME}_gpu COMMAND $<TARGET_FILE:${PROJECT_NAME}> --gpu
    LABELS unit
    TIMEOUT 120
    REQUIRES_TARGETS mne_viz_sdl)
mne_add_test(${PROJECT_NAME}_browser
    LABELS unit
    TIMEOUT 60
    REQUIRES_TARGETS mne_viz_sdl)
if(MNE_TEST_SKIPPED)
    return()
endif()

# Run the C++ side of the Emscripten bridge against in-process page callbacks, never a real picker or clipboard.
add_executable(${PROJECT_NAME}_browser test_viz_sdl_browser.cpp)
set(bridge ../../libs/mne/viz/backends/sdl/services/sdl_browser_services.cpp)
mne_test_private_sources(${PROJECT_NAME}_browser ${bridge})
target_link_libraries(${PROJECT_NAME}_browser PRIVATE mne_viz mne_base)
if(WITH_CODE_COV OR (WITH_SDL_CODE_COV AND NOT APPLE))
    set_source_files_properties(${bridge} PROPERTIES COMPILE_OPTIONS "--coverage;-O1;-g" SKIP_PRECOMPILE_HEADERS ON)
    target_link_options(${PROJECT_NAME}_browser PRIVATE --coverage)
endif()

# Qt-free: the SDL3 host on SDL's dummy video driver, and SDLOffscreenRenderer against the software renderer where a
# GPU device exists without a window (Metal; Vulkan with a driver). The white-box test of mne_viz_sdl pushes SDL
# events into the host, so it is the one target besides mne_viz_sdl that uses SDL itself (check_headers.py)
find_package(SDL3 CONFIG REQUIRED)
add_executable(${PROJECT_NAME} test_viz_sdl.cpp)
if(APPLE AND NOT IOS)
    enable_language(OBJCXX)
    target_sources(${PROJECT_NAME} PRIVATE test_mac_menus.mm)
    set_source_files_properties(test_mac_menus.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc" SKIP_PRECOMPILE_HEADERS ON)
    target_link_libraries(${PROJECT_NAME} PRIVATE "-framework AppKit")
    target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_TEST_APPKIT_MENUS)
endif()

target_link_libraries(${PROJECT_NAME} PRIVATE
  mne_viz_sdl
  mne_viz
  mne_base
  SDL3::SDL3
)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
