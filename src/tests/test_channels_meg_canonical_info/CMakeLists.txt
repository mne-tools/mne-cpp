# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# read_meg_canonical_info against mne.channels.read_meg_canonical_info of MNE-Python 1.13.2 (data/canonical_oracle.json)
cmake_minimum_required(VERSION 3.14)
project(test_channels_meg_canonical_info LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS unit parity
    TIMEOUT 60)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_channels_meg_canonical_info.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_channels mne_core mne_base Eigen3::Eigen)
target_compile_definitions(${PROJECT_NAME} PRIVATE CANONICAL_ORACLE_FILE="${CMAKE_CURRENT_SOURCE_DIR}/data/canonical_oracle.json")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
