# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_browse_ubm_search LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME} LABELS integration TIMEOUT 60 REQUIRES_TARGETS mne_browse_ui)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_browse_ubm_search.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_browse_ui)
if(TARGET mne_ml_onnx)
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        MNE_UBM_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/../test_ml_ubm_encoder/data/")
endif()
