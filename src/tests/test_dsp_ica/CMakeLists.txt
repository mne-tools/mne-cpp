# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_dsp_ica LANGUAGES CXX)

set(SOURCES test_dsp_ica.cpp)

add_executable(${PROJECT_NAME} ${SOURCES})
if(BUILD_SHARED_LIBS)
    mne_test_private_sources(${PROJECT_NAME} ../../libs/mne/dsp/ica/orica.cpp)
else()
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

set(MNE_LIBS_REQUIRED
  mne_base
  mne_core
  mne_dsp
  mne_math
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
