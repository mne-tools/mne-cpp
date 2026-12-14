# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# deface_mri against mne_bids.deface_mri of MNE-BIDS 0.21.0 (data/deface_oracle.json) on the T1 of the MNE sample subject
cmake_minimum_required(VERSION 3.14)
project(test_mri_deface LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 120
    REQUIRES_DATA
        MNE-sample-data/subjects/sample/mri/T1.mgz)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_mri_deface.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_mri mne_core mne_base Eigen3::Eigen)
target_compile_definitions(${PROJECT_NAME} PRIVATE DEFACE_ORACLE_FILE="${CMAKE_CURRENT_SOURCE_DIR}/data/deface_oracle.json")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
