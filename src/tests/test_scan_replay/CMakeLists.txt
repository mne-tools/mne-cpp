# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# T23.4: MNE Scan replays the sample recording into averages and dSPM with the sample's MEG inverse operator, as
# MNE-Python computes them (data/replay_oracle.json); the peaks of the JSON summaries of observe.result.
cmake_minimum_required(VERSION 3.14)
project(test_scan_replay LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 1920
    REQUIRES_TARGETS mne_scan_core
    REQUIRES_DATA
        MNE-sample-data/MEG/sample/sample_audvis_raw.fif
        MNE-sample-data/MEG/sample/sample_audvis-meg-oct-6-fwd.fif
        MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-fwd.fif
        MNE-sample-data/MEG/sample/sample_audvis-meg-vol-7-fwd.fif
        MNE-sample-data/MEG/sample/sample_audvis-cov.fif
        MNE-sample-data/subjects/sample/label/lh.aparc.annot
        MNE-sample-data/subjects/sample/label/rh.aparc.annot
        MNE-sample-data/subjects/fsaverage/label/rh.aparc.annot)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_scan_replay.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_scan_core mne_inv mne_fwd mne_io mne_core mne_base)
target_compile_definitions(${PROJECT_NAME} PRIVATE DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
