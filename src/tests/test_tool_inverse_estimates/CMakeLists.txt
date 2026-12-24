# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_tool_inverse_estimates LANGUAGES CXX)

if(WITH_CODE_COV)
  add_compile_options("--coverage" "-O1" "-g")
  add_link_options("--coverage")
endif()

set(SOURCES test_tool_inverse_estimates.cpp)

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

target_compile_definitions(${PROJECT_NAME} PRIVATE DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

foreach(tool IN ITEMS mne_average_estimates mne_make_uniform_stc mne_process_stc mne_volume_data2mri)
    if(TARGET ${tool})
        add_dependencies(${PROJECT_NAME} ${tool})
    endif()
endforeach()

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 360
    REQUIRES_DATA
        mne-cpp-test-data/MEG/sample
        mne-cpp-test-data/Result
        mne-cpp-test-data/subjects/sample
    REQUIRES_TARGETS
        mne_inverse_operator
        mne_compute_raw_inverse
        mne_make_movie
        mne_map_data
        mne_smooth)
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
