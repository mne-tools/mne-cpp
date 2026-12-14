# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# label_adjacency and volume_label_adjacency against mne.label_adjacency and mne.volume_label_adjacency of MNE-Python
# 1.13.2 (data/label_adjacency_oracle.json) on the aparc, aparc.a2009s, aparc+aseg and aseg labels of the MNE sample subject
cmake_minimum_required(VERSION 3.14)
project(test_fwd_label_adjacency LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 300
    REQUIRES_DATA
        MNE-sample-data/subjects/sample/bem/sample-oct-6-src.fif
        MNE-sample-data/subjects/sample/bem/volume-7mm-src.fif
        MNE-sample-data/subjects/sample/mri/aparc+aseg.mgz)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_fwd_label_adjacency.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_fwd mne_fs mne_base Eigen3::Eigen)
target_compile_definitions(${PROJECT_NAME} PRIVATE LABEL_ADJACENCY_ORACLE_FILE="${CMAKE_CURRENT_SOURCE_DIR}/data/label_adjacency_oracle.json")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
