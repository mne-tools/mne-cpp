# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_setup_forward_model LANGUAGES CXX)

# Code-coverage instrumentation for Pattern 2 test
if(WITH_CODE_COV)
  add_compile_options("--coverage" "-O1" "-g")
  add_link_options("--coverage")
endif()

set(SOURCES
    test_setup_forward_model.cpp
    ../../tools/forward/mne_setup_forward_model/mne_setup_forward_model_settings.cpp
    ../../tools/forward/mne_setup_forward_model/setupforwardmodel.cpp
)

set(HEADERS
    ../../tools/forward/mne_setup_forward_model/mne_setup_forward_model_settings.h
    ../../tools/forward/mne_setup_forward_model/setupforwardmodel.h
)

add_executable(${PROJECT_NAME} ${SOURCES} ${HEADERS})

target_link_libraries(${PROJECT_NAME} PRIVATE
    mne_base
    mne_core
    mne_fs
    mne_fwd
    mne_io
    mne_mri
    Eigen3::Eigen
)

set_target_properties(${PROJECT_NAME} PROPERTIES
    WIN32_EXECUTABLE FALSE
    MACOSX_BUNDLE FALSE
)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS unit
    TIMEOUT 60)
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
