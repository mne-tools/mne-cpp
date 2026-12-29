# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# T23.4: MNE Scan replays the sample recording into averages and dSPM with the sample's MEG inverse operator, as
# MNE-Python computes them (data/replay_oracle.json); the peaks of the JSON summaries of observe.result.
cmake_minimum_required(VERSION 3.14)
project(test_scan_replay LANGUAGES CXX)

enable_testing()
mne_add_test(test_scan_ubm_stream LABELS integration TIMEOUT 60 REQUIRES_TARGETS mne_scan_core)
if(NOT MNE_TEST_SKIPPED)
    add_executable(test_scan_ubm_stream test_scan_ubm_stream.cpp)
    target_link_libraries(test_scan_ubm_stream PRIVATE mne_scan_core mne_ml)
    set_target_properties(test_scan_ubm_stream PROPERTIES WIN32_EXECUTABLE FALSE MACOSX_BUNDLE FALSE)
endif()

# T33.1 runs independently of the sample recording, with synthetic EEG and a replay from memory.
mne_add_test(test_scan_alpha
    LABELS integration parity
    TIMEOUT 60
    REQUIRES_TARGETS mne_scan_core)
if(NOT MNE_TEST_SKIPPED)
    add_executable(test_scan_alpha test_scan_alpha.cpp)
    target_link_libraries(test_scan_alpha PRIVATE mne_scan_core mne_engine mne_mna mne_core mne_base Eigen3::Eigen)
    set_target_properties(test_scan_alpha PROPERTIES WIN32_EXECUTABLE FALSE MACOSX_BUNDLE FALSE)
endif()

# One test per replay of the sample recording, each with the time limit to itself: five times its longest run in the
# coverage job of CI (a replay took up to 400 s there before the source estimate stopped estimating every sample nobody
# reads; the auditory example ran into its 800 s deadline, so it has the longest limit there is). The checks without a
# replay run on their own.
set(SAMPLE MNE-sample-data/MEG/sample)
set(SUBJECTS MNE-sample-data/subjects)
mne_add_test(${PROJECT_NAME}_peaks
    COMMAND $<TARGET_FILE:${PROJECT_NAME}> findsThePeaksOfEvokedResponses placesThePeakOfAnEstimate
    LABELS integration
    TIMEOUT 300
    REQUIRES_TARGETS mne_scan_core
    REQUIRES_DATA ${SAMPLE}/sample_audvis-meg-oct-6-fwd.fif ${SUBJECTS}/sample/label/lh.aparc.annot ${SUBJECTS}/sample/label/rh.aparc.annot
                  ${SUBJECTS}/fsaverage/label/rh.aparc.annot)
mne_add_test(${PROJECT_NAME}_sample
    COMMAND $<TARGET_FILE:${PROJECT_NAME}> replaysTheSampleRecordingLikeMnePython
    LABELS integration parity
    TIMEOUT 2000
    REQUIRES_TARGETS mne_scan_core
    REQUIRES_DATA ${SAMPLE}/sample_audvis_raw.fif ${SAMPLE}/sample_audvis-meg-oct-6-fwd.fif ${SAMPLE}/sample_audvis-cov.fif
                  ${SUBJECTS}/sample/label/lh.aparc.annot ${SUBJECTS}/sample/label/rh.aparc.annot)
mne_add_test(${PROJECT_NAME}_auditory
    COMMAND $<TARGET_FILE:${PROJECT_NAME}> localizesTheAuditoryExampleAfterTheTone
    LABELS integration parity
    TIMEOUT 3600
    REQUIRES_TARGETS mne_scan_core
    REQUIRES_DATA ${SAMPLE}/sample_audvis_raw.fif ${SAMPLE}/sample_audvis-meg-oct-6-fwd.fif ${SUBJECTS}/sample/label/lh.aparc.annot
                  ${SUBJECTS}/sample/label/rh.aparc.annot)
mne_add_test(${PROJECT_NAME}_eeg
    COMMAND $<TARGET_FILE:${PROJECT_NAME}> localizesEegOnlyWithTheAverageReference
    LABELS integration parity
    TIMEOUT 2000
    REQUIRES_TARGETS mne_scan_core
    REQUIRES_DATA ${SAMPLE}/sample_audvis_raw.fif ${SAMPLE}/sample_audvis-meg-eeg-oct-6-fwd.fif ${SAMPLE}/sample_audvis-cov.fif
                  ${SUBJECTS}/sample/label/lh.aparc.annot ${SUBJECTS}/sample/label/rh.aparc.annot)
mne_add_test(${PROJECT_NAME}_volume
    COMMAND $<TARGET_FILE:${PROJECT_NAME}> localizesInTheVolumeWithFreeOrientations
    LABELS integration parity
    TIMEOUT 2000
    REQUIRES_TARGETS mne_scan_core
    REQUIRES_DATA ${SAMPLE}/sample_audvis_raw.fif ${SAMPLE}/sample_audvis-meg-vol-7-fwd.fif ${SAMPLE}/sample_audvis-cov.fif)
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
