# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(ex_mri_closed_loop LANGUAGES CXX)

# The C++23 standard library only: no MNE-CPP library, no Eigen, no Qt.
find_package(Threads REQUIRED)
add_executable(${PROJECT_NAME} main.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE Threads::Threads)

if(BUILD_TESTS)
    # Runs the example and checks its exit code and the key facts of its telemetry.
    mne_add_test(${PROJECT_NAME} LABELS example integration TIMEOUT 120
        COMMAND ${CMAKE_COMMAND} -DEXAMPLE=$<TARGET_FILE:${PROJECT_NAME}> -P ${CMAKE_CURRENT_SOURCE_DIR}/check_telemetry.cmake)
endif()
