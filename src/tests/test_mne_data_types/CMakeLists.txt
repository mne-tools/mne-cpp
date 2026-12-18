# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_mne_data_types LANGUAGES CXX)

# EvokedValues is private to mne_inv, so the test compiles it
set(SOURCES
    test_mne_data_types.cpp
)

add_executable(${PROJECT_NAME} ${SOURCES})
mne_test_private_sources(${PROJECT_NAME}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../libs/mne/inv/dipole_fit/detail/evoked_values.cpp
)

set(MNE_LIBS_REQUIRED
  mne_base
  mne_core
  mne_fs
  mne_fwd
  mne_inv
  mne_io
  mne_math
  mne_mri
)

target_link_libraries(${PROJECT_NAME} PRIVATE
 ${MNE_LIBS_REQUIRED} Eigen3::Eigen)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

# Register with CTest
enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration
    TIMEOUT 240
    REQUIRES_DATA
        mne-cpp-test-data/MEG/sample
        mne-cpp-test-data/Result
        mne-cpp-test-data/subjects/sample)
