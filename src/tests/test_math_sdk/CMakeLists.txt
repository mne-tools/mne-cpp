# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_math_sdk LANGUAGES CXX)

add_executable(${PROJECT_NAME} test_math_sdk.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_math)
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

enable_testing()
mne_add_test(${PROJECT_NAME} LABELS unit TIMEOUT 60)
