# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Qt-free: mne_analyze in Qt, SDL and headless for a few frames, and --headless --control driven over the control channel as an agent would drive it - the sample
# data opened, the dSPM of the auditory response with the MEG and with the MEG and EEG inverse operator against
# MNE-Python (test_analyze_core/data/analyze_oracle.json), undo, ui.inspect and ui.screenshot, the Anatomy step's source space,
# BEM model and solution and head surface as jobs against MNE-Python (test_fwd_anatomy_setup/data/anatomy_oracle.json), the
# Alignment step's coregistration against mne.coreg.Coregistration (test_fwd_head_to_mri_fit/data/coreg_oracle.json), the Forward,
# Covariance, Inverse, Results, Labels, Morph and Movie steps against MNE-Python (test_analyze_core/data/cookbook_oracle.json), the
# analyze.preprocess.* jobs against the library functions MNE-Python's oracles check (test_dsp_*_python), app.quit
cmake_minimum_required(VERSION 3.14)
project(test_analyze_headless LANGUAGES CXX)

enable_testing()
# The executable without data: its registry, headless, and its window in Qt and in SDL for a few frames
mne_add_test(mne_analyze_registry COMMAND $<TARGET_FILE:mne_analyze> --registry-json LABELS unit TIMEOUT 120 REQUIRES_TARGETS mne_analyze)
mne_add_test(mne_analyze_headless COMMAND $<TARGET_FILE:mne_analyze> --headless --control --frames 20 LABELS unit TIMEOUT 120
             REQUIRES_TARGETS mne_analyze)
mne_add_test(mne_analyze_qt COMMAND $<TARGET_FILE:mne_analyze> --backend qt --frames 5 ENVIRONMENT QT_QPA_PLATFORM=offscreen
             LABELS unit TIMEOUT 120 REQUIRES_TARGETS mne_analyze mne_viz_qt)
mne_add_test(mne_analyze_sdl COMMAND $<TARGET_FILE:mne_analyze> --backend sdl --frames 5 ENVIRONMENT SDL_VIDEODRIVER=dummy
             LABELS unit TIMEOUT 120 REQUIRES_TARGETS mne_analyze mne_viz_sdl)

# One application per part, so each part has the time limit to itself (the coverage build is five times slower):
# the sample data and its estimates, the Anatomy and Alignment steps, and the cookbook with the covariance estimators
set(HEADLESS_DATA
        MNE-sample-data/MEG/sample/sample_audvis-ave.fif
        MNE-sample-data/MEG/sample/sample_audvis-meg-oct-6-meg-inv.fif
        MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-meg-eeg-inv.fif
        MNE-sample-data/MEG/sample/sample_audvis_raw-trans.fif
        MNE-sample-data/MEG/sample/sample_audvis_raw.fif
        MNE-sample-data/MEG/sample/sample_audvis_filt-0-40_raw.fif
        MNE-sample-data/subjects/sample/mri/orig.mgz
        MNE-sample-data/subjects/sample/mri/transforms/talairach.xfm
        MNE-sample-data/subjects/sample/surf/lh.inflated
        MNE-sample-data/subjects/sample/surf/lh.sphere
        MNE-sample-data/subjects/sample/surf/lh.seghead
        MNE-sample-data/subjects/sample/bem/outer_skin.surf
        MNE-sample-data/subjects/sample/mri/T1.mgz
        MNE-sample-data/MEG/sample/ernoise_raw.fif
        MNE-sample-data/subjects/sample/bem/sample-oct-6-src.fif
        MNE-sample-data/subjects/sample/bem/sample-5120-5120-5120-bem-sol.fif
        MNE-sample-data/subjects/fsaverage/surf/lh.sphere.reg
        MNE-sample-data/subjects/fsaverage/label/lh.aparc.annot)
mne_add_test(${PROJECT_NAME}
    COMMAND $<TARGET_FILE:${PROJECT_NAME}> results
    LABELS integration parity
    TIMEOUT 900
    REQUIRES_TARGETS mne_analyze
    REQUIRES_DATA ${HEADLESS_DATA})
mne_add_test(${PROJECT_NAME}_anatomy
    COMMAND $<TARGET_FILE:${PROJECT_NAME}> anatomy
    LABELS integration parity
    TIMEOUT 1175
    REQUIRES_TARGETS mne_analyze
    REQUIRES_DATA ${HEADLESS_DATA})
mne_add_test(${PROJECT_NAME}_cookbook
    COMMAND $<TARGET_FILE:${PROJECT_NAME}> cookbook
    LABELS integration parity
    TIMEOUT 1235
    REQUIRES_TARGETS mne_analyze
    REQUIRES_DATA ${HEADLESS_DATA})
mne_add_test(${PROJECT_NAME}_preprocess
    COMMAND $<TARGET_FILE:${PROJECT_NAME}> preprocess
    LABELS integration parity
    TIMEOUT 900
    REQUIRES_TARGETS mne_analyze
    REQUIRES_DATA ${HEADLESS_DATA} mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif MNE-sample-data/MEG/sample/sample_audvis-meg-oct-6-fwd.fif)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_analyze_headless.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_engine mne_inv mne_fwd mne_dsp mne_math mne_io mne_core mne_base Eigen3::Eigen)
target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_ANALYZE_EXECUTABLE="$<TARGET_FILE:mne_analyze>"
                                                   ORACLE_FILE="${CMAKE_CURRENT_SOURCE_DIR}/../test_analyze_core/data/analyze_oracle.json"
                                                   ANATOMY_ORACLE_FILE="${CMAKE_CURRENT_SOURCE_DIR}/../test_fwd_anatomy_setup/data/anatomy_oracle.json"
                                                   COREG_ORACLE_FILE="${CMAKE_CURRENT_SOURCE_DIR}/../test_fwd_head_to_mri_fit/data/coreg_oracle.json"
                                                   COOKBOOK_ORACLE_FILE="${CMAKE_CURRENT_SOURCE_DIR}/../test_analyze_core/data/cookbook_oracle.json"
                                                   FORWARD_ORACLE_FILE="${CMAKE_CURRENT_SOURCE_DIR}/../test_fwd_sample_forward/data/forward_oracle.json"
                                                   COVARIANCE_ORACLE_FILE="${CMAKE_CURRENT_SOURCE_DIR}/../test_stats_covariance_estimation/data/covariance_oracle.json")
# The test starts the application headless
add_dependencies(${PROJECT_NAME} mne_analyze)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
