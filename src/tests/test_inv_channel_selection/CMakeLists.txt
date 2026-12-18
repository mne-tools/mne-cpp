# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_inv_channel_selection LANGUAGES CXX)

find_package(Eigen3 REQUIRED)

# FilteredRawReader is private to mne_inv, so the test compiles it
set(SOURCES
    test_inv_channel_selection.cpp
)

add_executable(${PROJECT_NAME} ${SOURCES})
mne_test_private_sources(${PROJECT_NAME}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../libs/mne/inv/dipole_fit/detail/filtered_raw_reader.cpp
)

target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../libs)

target_link_libraries(${PROJECT_NAME} PRIVATE
    Eigen3::Eigen
    mne_base
    mne_channels
    mne_core
    mne_fs
    mne_fwd
    mne_inv
    mne_io
    mne_mri)

mne_add_test(${PROJECT_NAME}
    LABELS unit
    TIMEOUT 60)
