# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_inv_raw_proj_comp LANGUAGES CXX)

# FilteredRawReader and EvokedValues are private to mne_inv, so the test compiles them
set(SOURCES
    test_inv_raw_proj_comp.cpp
)

add_executable(${PROJECT_NAME} ${SOURCES})
mne_test_private_sources(${PROJECT_NAME}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../libs/mne/inv/dipole_fit/detail/filtered_raw_reader.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../libs/mne/inv/dipole_fit/detail/evoked_values.cpp
)

set(MNE_LIBS_REQUIRED
    mne_base
    mne_channels
    mne_core
    mne_fs
    mne_fwd
    mne_inv
    mne_io
    mne_mri
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    ${MNE_LIBS_REQUIRED}
    Eigen3::Eigen
)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration
    TIMEOUT 60
    REQUIRES_DATA
        mne-cpp-test-data/MEG/sample)
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
