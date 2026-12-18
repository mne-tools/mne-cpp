# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Tests mne_launcher (T28.2): its commands, JSON results and exit codes against a local signed manifest, the agent
# consent that mne_mcp honours, and the build's own mne_launcher installed from a manifest that
# scripts/release/make_manifest.py makes of a staged copy of the build (with Python 3; skipped without). Qt-free.
cmake_minimum_required(VERSION 3.14)
project(test_mne_launcher LANGUAGES CXX)

mne_add_test(${PROJECT_NAME}
    LABELS integration
    TIMEOUT 1020
    REQUIRES_TARGETS mne_launcher mne_mcp)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_mne_launcher.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
    mne_engine
    mne_network
    mne_base)

target_compile_definitions(${PROJECT_NAME} PRIVATE REPO_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/../../..")

add_dependencies(${PROJECT_NAME} mne_launcher mne_mcp)
# Its background command looks for the window's program next to it
if(TARGET mne_launcher_gui)
    add_dependencies(${PROJECT_NAME} mne_launcher_gui)
endif()

set_target_properties(${PROJECT_NAME} PROPERTIES
    WIN32_EXECUTABLE FALSE
    MACOSX_BUNDLE FALSE)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
