# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Qt-free: the window of MNE Analyze without a toolkit - welcome screen, sample data, views, steps, rail, inspector,
# picks, themes and the screenshots of ui.screenshot (written to MNE_CPP_FIGURE_DIR when it is set)
cmake_minimum_required(VERSION 3.14)
project(test_analyze_window LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 1400
    REQUIRES_TARGETS mne_analyze_app
    REQUIRES_DATA
        mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif
        MNE-sample-data/MEG/sample/sample_audvis-ave.fif
        MNE-sample-data/MEG/sample/sample_audvis-meg-oct-6-meg-inv.fif
        MNE-sample-data/MEG/sample/sample_audvis_raw-trans.fif
        MNE-sample-data/MEG/sample/sample_audvis_raw.fif
        MNE-sample-data/subjects/sample/surf/lh.seghead
        MNE-sample-data/subjects/sample/surf/lh.inflated
        MNE-sample-data/subjects/sample/surf/lh.pial
        MNE-sample-data/subjects/sample/mri/T1.mgz
        MNE-sample-data/subjects/sample/mri/orig.mgz
        MNE-sample-data/subjects/sample/mri/transforms/talairach.xfm)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_analyze_window.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_analyze_app)
target_compile_definitions(${PROJECT_NAME} PRIVATE DECODING_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../workflows/mne-analyze"
                                                   ORACLE_FILE="${CMAKE_CURRENT_SOURCE_DIR}/../test_analyze_core/data/analyze_oracle.json"
                                                   COREG_ORACLE_FILE="${CMAKE_CURRENT_SOURCE_DIR}/../test_fwd_head_to_mri_fit/data/coreg_oracle.json")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
