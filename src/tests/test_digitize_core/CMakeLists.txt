# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Qt-free: the core of MNE Digitize - standard montages against MNE-Python, montages of a FIFF digitization, the
# simulated head of a montage, the head surfaces, and the digitize.* commands digitizing the MNE sample subject with
# undo, structured errors, saving, the reference check and the session document. The parts that need the MNE sample
# data skip without it.
cmake_minimum_required(VERSION 3.14)
project(test_digitize_core LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 300
    REQUIRES_TARGETS mne_digitize_core)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_digitize_core.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_digitize_core)
target_compile_definitions(${PROJECT_NAME} PRIVATE ORACLE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../test_acq_fiff_head_digitization/data")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
