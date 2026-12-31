# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_tool_data_pipeline LANGUAGES CXX)

set(SOURCES
    test_tool_data_pipeline.cpp
)

add_executable(${PROJECT_NAME} ${SOURCES})

target_link_libraries(${PROJECT_NAME} PRIVATE
    mne_base
    mne_core
    mne_fs
    mne_fwd
    mne_inv
    mne_io
    mne_mri
    Eigen3::Eigen
)

foreach(CLI_TOOL IN ITEMS
    mne_add_triggers
    mne_average_estimates
    mne_check_eeg_locations
    mne_compute_mne
    mne_convert_ncov
    mne_dacq_annotator
    mne_eximia2fiff
    mne_evoked_data_summary
    mne_fix_stim14
    mne_insert_4D_comp
    mne_list_coil_def
    mne_list_proj
    mne_label_ssp
    mne_map_data
    mne_make_uniform_stc
    mne_process_stc
    mne_rename_channels
    mne_sensor_locations
    mne_transform_points
    mne_volume_data2mri
)
    if(TARGET ${CLI_TOOL})
        add_dependencies(${PROJECT_NAME} ${CLI_TOOL})
    endif()
endforeach()

set_target_properties(${PROJECT_NAME} PROPERTIES
    WIN32_EXECUTABLE FALSE
    MACOSX_BUNDLE FALSE
)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration slow parity
    TIMEOUT 600
    REQUIRES_DATA
        mne-cpp-test-data/BIDS/sub-01
        mne-cpp-test-data/EEG
        mne-cpp-test-data/MEG/sample
        mne-cpp-test-data/Result
        mne-cpp-test-data/subjects/sample)
target_compile_definitions(${PROJECT_NAME} PRIVATE TOOL_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
