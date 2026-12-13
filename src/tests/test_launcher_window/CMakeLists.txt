# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Qt-free: MNE Launcher's window without a toolkit (T28.3) - the catalog, the session, the window on the shared frame
# driven by its commands and clicks, the palette, the icons and the tray image - on a local catalog signed with a key
# made at test time; and the program mne_launcher_gui: its registry, headless and its window with SDL for a few frames,
# on a root of its own whose catalog is a file that is not there (no network)
cmake_minimum_required(VERSION 3.14)
project(test_launcher_window LANGUAGES CXX)

set(_root ${CMAKE_CURRENT_BINARY_DIR}/launcher-root)
file(WRITE ${_root}/policy.json "{\"launcher\": {\"manifest_url\": \"${_root}/no-catalog/{channel}/manifest.json\"}}\n")
set(_environment MNE_LAUNCHER_ROOT=${_root} MNE_CPP_POLICY=${_root}/policy.json MNE_CPP_SETTINGS_DIR=${_root}/settings MNE_CPP_UPDATE_CHECK=0)
enable_testing()
mne_add_test(mne_launcher_gui_registry COMMAND $<TARGET_FILE:mne_launcher_gui> --registry-json ENVIRONMENT ${_environment}
             LABELS unit TIMEOUT 120 REQUIRES_TARGETS mne_launcher_gui)
mne_add_test(mne_launcher_gui_headless COMMAND $<TARGET_FILE:mne_launcher_gui> --headless --control --frames 20 ENVIRONMENT ${_environment}
             LABELS unit TIMEOUT 120 REQUIRES_TARGETS mne_launcher_gui)
mne_add_test(mne_launcher_gui_sdl COMMAND $<TARGET_FILE:mne_launcher_gui> --backend sdl --frames 5 ENVIRONMENT SDL_VIDEODRIVER=dummy ${_environment}
             LABELS unit TIMEOUT 120 REQUIRES_TARGETS mne_launcher_gui mne_viz_sdl)

mne_add_test(${PROJECT_NAME}
    LABELS integration
    TIMEOUT 300
    REQUIRES_TARGETS mne_launcher_ui)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_launcher_window.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_launcher_ui mne_network)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
