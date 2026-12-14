# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Epochs::selection, Epochs::drop_log and Epochs::resetIndex against mne.Epochs.selection, drop_log and reset_index of
# MNE-Python 1.13.2 (data/drop_log_oracle.json) on the left-ear tones of the MNE sample data
cmake_minimum_required(VERSION 3.14)
project(test_core_epochs_drop_log LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 120
    REQUIRES_DATA
        MNE-sample-data/MEG/sample/sample_audvis_raw.fif)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_core_epochs_drop_log.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_io mne_core mne_base Eigen3::Eigen)
target_compile_definitions(${PROJECT_NAME} PRIVATE DROP_LOG_ORACLE_FILE="${CMAKE_CURRENT_SOURCE_DIR}/data/drop_log_oracle.json")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
