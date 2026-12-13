# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# fit_music_dipoles (RAP-MUSIC, TRAP-MUSIC) against mne.beamformer.rap_music and trap_music of MNE-Python 1.11
# (data/music_oracle.json): sources, positions, orientations, amplitudes, goodness of fit, subspace correlations and
# explained variance of the dipoles of the left auditory response of the MNE sample data
cmake_minimum_required(VERSION 3.14)
project(test_inv_music_dipoles LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 600
    REQUIRES_DATA
        MNE-sample-data/MEG/sample/sample_audvis-ave.fif
        MNE-sample-data/MEG/sample/sample_audvis-cov.fif
        MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-fwd.fif)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_inv_music_dipoles.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_inv mne_fwd mne_io mne_core mne_base Eigen3::Eigen)
target_compile_definitions(${PROJECT_NAME} PRIVATE MUSIC_ORACLE_FILE="${CMAKE_CURRENT_SOURCE_DIR}/data/music_oracle.json")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
