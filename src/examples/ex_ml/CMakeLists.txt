# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(ex_ml LANGUAGES CXX)

add_executable(${PROJECT_NAME} main.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
  mne_ml
  mne_pybridge
  mne_base
  mne_viz
  Eigen3::Eigen
)

# The ONNX backend of mne_ml, when ONNX Runtime is available (defines MNE_USE_ONNXRUNTIME)
if(TARGET mne_ml_onnx)
  target_link_libraries(${PROJECT_NAME} PRIVATE mne_ml_onnx)
endif()

# Small ONNX fixture (data/make_fixture.py), read from the source tree
target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_EX_ML_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

if(BUILD_TESTS)
    mne_add_test(${PROJECT_NAME} LABELS example unit TIMEOUT 120)
endif()
