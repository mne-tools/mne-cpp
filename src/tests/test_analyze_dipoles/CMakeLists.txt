# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Qt-free: the Dipoles step of mne_analyze --headless over the control channel against mne.fit_dipole of MNE-Python 1.13
# (test_analyze_core/data/dipole_oracle.json) - positions, orientations, amplitudes, goodness of fit, khi^2 and confidence
# volumes of the auditory N100 dipoles and the label of the best one - with undo, .dip and .bdip files and refused input;
# RAP-MUSIC and TRAP-MUSIC against mne.beamformer.rap_music and trap_music (test_inv_music_dipoles/data/music_oracle.json);
# DipoleFit against MNE-C's own fit of the sample data (sample_audvis_set1.dip)
cmake_minimum_required(VERSION 3.14)
project(test_analyze_dipoles LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 600
    REQUIRES_TARGETS mne_analyze
    REQUIRES_DATA
        MNE-sample-data/MEG/sample/sample_audvis-ave.fif
        MNE-sample-data/MEG/sample/sample_audvis-cov.fif
        MNE-sample-data/MEG/sample/ernoise-cov.fif
        MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-fwd.fif
        MNE-sample-data/MEG/sample/sample_audvis-eeg-oct-6-fwd.fif
        MNE-sample-data/MEG/sample/sample_audvis-meg-oct-6-fwd.fif
        MNE-sample-data/MEG/sample/sample_audvis-meg-oct-6-meg-inv.fif
        MNE-sample-data/MEG/sample/sample_audvis_raw-trans.fif
        MNE-sample-data/MEG/sample/sample_audvis_set1.dip
        MNE-sample-data/subjects/sample/bem/sample-5120-bem-sol.fif
        MNE-sample-data/subjects/sample/surf/lh.white
        MNE-sample-data/subjects/sample/label/lh.aparc.annot
        MNE-sample-data/subjects/sample/mri/T1.mgz)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_analyze_dipoles.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_engine mne_inv mne_io mne_core mne_base Eigen3::Eigen)
target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_ANALYZE_EXECUTABLE="$<TARGET_FILE:mne_analyze>"
                                                   DIPOLE_ORACLE_FILE="${CMAKE_CURRENT_SOURCE_DIR}/../test_analyze_core/data/dipole_oracle.json"
                                                   MUSIC_ORACLE_FILE="${CMAKE_CURRENT_SOURCE_DIR}/../test_inv_music_dipoles/data/music_oracle.json")
# The test starts the application headless
add_dependencies(${PROJECT_NAME} mne_analyze)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
