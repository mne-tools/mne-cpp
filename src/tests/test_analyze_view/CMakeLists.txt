# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Qt-free: the view of MNE Analyze that MNE Inspect had - playback, several estimates, surfaces, BEM layers, sensors
# and digitizer points by kind, the field on the helmet and the scalp, connectivity, several views
cmake_minimum_required(VERSION 3.14)
project(test_analyze_view LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 600
    REQUIRES_TARGETS mne_analyze_core
    REQUIRES_DATA
        MNE-sample-data/MEG/sample/sample_audvis-ave.fif
        MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-lh.stc
        MNE-sample-data/MEG/sample/sample_audvis-eeg-lh.stc
        MNE-sample-data/MEG/sample/sample_audvis_raw-trans.fif
        MNE-sample-data/subjects/sample/bem/sample-5120-5120-5120-bem.fif
        MNE-sample-data/MEG/sample/sample_audvis-meg-oct-6-meg-inv.fif)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_analyze_view.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_analyze_core)
target_compile_definitions(${PROJECT_NAME} PRIVATE DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
