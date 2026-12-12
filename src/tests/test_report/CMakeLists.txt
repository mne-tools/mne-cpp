# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_report LANGUAGES CXX)

set(SOURCES test_report.cpp)

add_executable(${PROJECT_NAME} ${SOURCES})

target_link_libraries(${PROJECT_NAME} PRIVATE
    mne_base
    mne_channels
    mne_connectivity
    mne_core
    mne_dsp
    mne_engine
    mne_fs
    mne_fwd
    mne_inv
    mne_io
    mne_ml
    mne_mna
    mne_mri
    mne_pybridge
    mne_viz
    Eigen3::Eigen
)

set_target_properties(${PROJECT_NAME} PROPERTIES
    FOLDER "tests"
)

# Register with CTest
enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS unit
    TIMEOUT 60)
