# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(ex_acq_polhemus LANGUAGES CXX)

add_executable(${PROJECT_NAME} main.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
  Eigen3::Eigen
  mne_acq_polhemus
  mne_acq_devices
  mne_viz
)

set_target_properties(${PROJECT_NAME} PROPERTIES MACOSX_BUNDLE FALSE WIN32_EXECUTABLE FALSE)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

if(BUILD_TESTS)
    mne_add_test(${PROJECT_NAME} LABELS example unit TIMEOUT 120)
endif()
