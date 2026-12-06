# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# The engine nodes of MNE Scan (T4.2) on synthetic data: registration with parameter descriptions, live parameters,
# published results and allocation-free blocks; Qt-free, also run under RealtimeSanitizer (Realtime CI job)
cmake_minimum_required(VERSION 3.14)
project(test_engine_scan_nodes LANGUAGES CXX)

add_executable(${PROJECT_NAME} test_engine_scan_nodes.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_engine mne_dsp mne_core mne_base Eigen3::Eigen)

set_target_properties(${PROJECT_NAME} PROPERTIES WIN32_EXECUTABLE FALSE MACOSX_BUNDLE FALSE)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

mne_add_test(${PROJECT_NAME}
    LABELS unit
    TIMEOUT 120)
