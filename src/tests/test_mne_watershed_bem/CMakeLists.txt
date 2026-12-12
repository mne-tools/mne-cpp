# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_mne_watershed_bem LANGUAGES CXX)

set(SOURCES
    test_mne_watershed_bem.cpp
)

add_executable(${PROJECT_NAME} ${SOURCES})

set(MNE_LIBS_REQUIRED
  mne_base
  mne_core
  mne_fs
  mne_fwd
  mne_io
  mne_mri
)

target_link_libraries(${PROJECT_NAME} PRIVATE
  ${MNE_LIBS_REQUIRED}
  Eigen3::Eigen
)

# FreeSurfer is replaced by copies of mne_freesurfer_stub that write the fixtures in data/
add_dependencies(${PROJECT_NAME} mne_freesurfer_stub)
target_compile_definitions(${PROJECT_NAME} PRIVATE
  DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data"
  MNE_FREESURFER_STUB="$<TARGET_FILE:mne_freesurfer_stub>")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

# Register with CTest
enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 60)
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
