# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_dsp_streaming_kernels LANGUAGES CXX)

set(SOURCES test_dsp_streaming_kernels.cpp)

add_executable(${PROJECT_NAME} ${SOURCES})

set(MNE_LIBS_REQUIRED
  mne_base
  mne_core
  mne_math
  mne_dsp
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
    LABELS unit
    TIMEOUT 60)

add_executable(test_dsp_asr test_dsp_asr.cpp)
target_link_libraries(test_dsp_asr PRIVATE mne_dsp mne_math Eigen3::Eigen)
mne_add_test(test_dsp_asr
    LABELS unit
    TIMEOUT 60)
