# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_api_registry LANGUAGES CXX)

set(SOURCES
    test_api_registry.cpp
)

add_executable(${PROJECT_NAME} ${SOURCES})

target_link_libraries(${PROJECT_NAME} PRIVATE
  mne_base
)

# The registry and the trees it names live in the source tree, wherever the binaries are written.
cmake_path(SET MNE_REPO_ROOT NORMALIZE "${CMAKE_CURRENT_SOURCE_DIR}/../../..")
target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_REPO_ROOT="${MNE_REPO_ROOT}")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

# Register with CTest
enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS unit
    TIMEOUT 60)
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
