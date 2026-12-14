# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# GradientRemover and remove_fmri_gradient_artifact against mne.preprocessing.GradientRemover and
# remove_fmri_gradient_artifact of MNE-Python 1.13.2 (data/gradient_oracle.json) on a closed-form EEG-fMRI recording
cmake_minimum_required(VERSION 3.14)
project(test_dsp_gradient_remover LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS unit parity
    TIMEOUT 60)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_dsp_gradient_remover.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_dsp mne_core mne_base Eigen3::Eigen)
target_compile_definitions(${PROJECT_NAME} PRIVATE GRADIENT_ORACLE_FILE="${CMAKE_CURRENT_SOURCE_DIR}/data/gradient_oracle.json")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
