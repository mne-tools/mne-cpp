# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_rt_server_fiff_replay LANGUAGES CXX)

add_executable(${PROJECT_NAME} test_rt_server_fiff_replay.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
    mne_acq
    mne_acq_fiff
    mne_base
    mne_core
    mne_io
    mne_network
    Eigen3::Eigen)

target_compile_definitions(${PROJECT_NAME} PRIVATE
    MNE_CTF_COMP_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../test_fwd_ctf_comp_python/data")

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

set_target_properties(${PROJECT_NAME} PROPERTIES WIN32_EXECUTABLE FALSE MACOSX_BUNDLE FALSE)

add_dependencies(${PROJECT_NAME} mne_rt_server)

# The servers listen on free pairs of ports (--port 0), so the test runs in parallel with others.
mne_add_test(${PROJECT_NAME}
    LABELS integration
    TIMEOUT 60)
