# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_io_mef_python LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS unit parity
    TIMEOUT 120)
if(MNE_TEST_SKIPPED)
    return()
endif()

# AES-128 is private to mne_io, so the test compiles it to check it against FIPS 197
add_executable(${PROJECT_NAME} test_io_mef_python.cpp)
mne_test_private_sources(${PROJECT_NAME}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../libs/mne/io/mef/aes128.cpp
)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_io mne_core mne_base Eigen3::Eigen)
target_compile_definitions(${PROJECT_NAME} PRIVATE MEF_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
