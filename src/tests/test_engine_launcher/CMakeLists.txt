# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_engine_launcher LANGUAGES CXX)

# Qt-free: the core of MNE Launcher (T28.1) against local manifests, archives and a loopback HTTP server, signed with a
# key made at test time; the JSON Schema of the manifest from doc/schemas
add_executable(${PROJECT_NAME} test_engine_launcher.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
  mne_engine
  mne_ml
  mne_network
  mne_base
)

target_compile_definitions(${PROJECT_NAME} PRIVATE
  LAUNCHER_SCHEMA="${CMAKE_CURRENT_SOURCE_DIR}/../../../doc/schemas/launcher-manifest.schema.json")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS unit
    TIMEOUT 300)
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
