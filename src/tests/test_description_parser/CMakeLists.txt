# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_description_parser LANGUAGES CXX)

# Code-coverage instrumentation for the compiled mne_process_raw source
if(WITH_CODE_COV)
  add_compile_options("--coverage" "-O1" "-g")
  add_link_options("--coverage")
endif()

set(SOURCES
    test_description_parser.cpp
    ../../tools/preprocessing/mne_process_raw/description_parser.cpp
    ../../tools/preprocessing/mne_process_raw/description_parser.h
)

add_executable(${PROJECT_NAME} ${SOURCES})

set(MNE_LIBS_REQUIRED
  mne_base
  mne_core
)

target_link_libraries(${PROJECT_NAME} PRIVATE
  ${MNE_LIBS_REQUIRED}
  Eigen3::Eigen
)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

# Register with CTest
enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS unit
    TIMEOUT 60
)
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
