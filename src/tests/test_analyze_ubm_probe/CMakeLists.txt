# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_analyze_ubm_probe LANGUAGES CXX)

mne_add_test(${PROJECT_NAME} LABELS unit TIMEOUT 60 REQUIRES_TARGETS mne_analyze_core)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_analyze_ubm_probe.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_analyze_core mne_ml)
if(TARGET mne_ml_onnx)
    target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_ANALYZE_HAS_ONNX
        MNE_UBM_TEST_MODEL="${CMAKE_CURRENT_SOURCE_DIR}/../test_ml_ubm_encoder/data/ubm_test_encoder.onnx")
    if(TARGET mne_scan)
        target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_SCAN_EXECUTABLE="$<TARGET_FILE:mne_scan>")
        add_dependencies(${PROJECT_NAME} mne_scan)
    endif()
endif()
