# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# find_blinks against mne.preprocessing.eyetracking.find_blinks of MNE-Python 1.13.2 (data/blinks_oracle.json) on the
# pupil channels of the EyeLink test recording of the MNE testing data (data/eyelink_pupil_raw.fif)
cmake_minimum_required(VERSION 3.14)
project(test_dsp_find_blinks LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS unit parity
    TIMEOUT 60)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_dsp_find_blinks.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_dsp mne_io mne_core mne_base Eigen3::Eigen)
target_compile_definitions(${PROJECT_NAME} PRIVATE BLINKS_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
