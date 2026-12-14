# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# reconstruct_proj against mne.Evoked.reconstruct_proj of MNE-Python 1.13.2 (data/reconstruct_proj_oracle.json) on
# the evoked, raw and epoched sample data
cmake_minimum_required(VERSION 3.14)
project(test_dsp_reconstruct_proj LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 120
    REQUIRES_DATA
        mne-cpp-test-data/MEG/sample)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_dsp_reconstruct_proj.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_dsp mne_fwd mne_io mne_core mne_base Eigen3::Eigen)
target_compile_definitions(${PROJECT_NAME} PRIVATE RECONSTRUCT_PROJ_ORACLE_FILE="${CMAKE_CURRENT_SOURCE_DIR}/data/reconstruct_proj_oracle.json")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
