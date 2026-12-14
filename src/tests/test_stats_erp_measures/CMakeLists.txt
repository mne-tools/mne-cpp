# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# compute_erp_peak, compute_erp_area, compute_erp_fractional_peak_latency and compute_erp_fractional_area_latency
# against mne.stats.erp of MNE-Python 1.13.2 (data/erp_oracle.json) on the left-ear tone of the MNE sample data
cmake_minimum_required(VERSION 3.14)
project(test_stats_erp_measures LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS unit parity
    TIMEOUT 120
    REQUIRES_DATA
        MNE-sample-data/MEG/sample/sample_audvis-ave.fif)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_stats_erp_measures.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_stats mne_io mne_core mne_base Eigen3::Eigen)
target_compile_definitions(${PROJECT_NAME} PRIVATE ERP_ORACLE_FILE="${CMAKE_CURRENT_SOURCE_DIR}/data/erp_oracle.json")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
