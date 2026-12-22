# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Qt-free: the core of MNE Analyze - file kinds, the File contents tile against MNE-Python, MNA projects, the MRI planes,
# the session and the analyze.* commands with undo and redo, the dSPM of the sample data against MNE-Python
cmake_minimum_required(VERSION 3.14)
project(test_analyze_core LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 765
    REQUIRES_TARGETS mne_analyze_core
    REQUIRES_DATA
        mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif
        mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif
        mne-cpp-test-data/subjects/sample/surf/lh.white
        mne-cpp-test-data/Result/parity/compute_raw_inverse/ref-lh.stc
        MNE-sample-data/MEG/sample/sample_audvis-ave.fif
        MNE-sample-data/MEG/sample/sample_audvis-meg-oct-6-meg-inv.fif
        MNE-sample-data/MEG/sample/sample_audvis_raw-trans.fif
        MNE-sample-data/MEG/sample/sample_audvis_raw.fif
        MNE-sample-data/MEG/sample/sample_audvis-meg-lh.stc
        MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-fwd.fif
        MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-meg-eeg-inv.fif
        MNE-sample-data/MEG/sample/sample_audvis-cov.fif
        MNE-sample-data/subjects/sample/label/lh.aparc.annot
        MNE-sample-data/MEG/sample/fsaverage_audvis-meg-lh.stc
        MNE-sample-data/subjects/fsaverage/surf/lh.white
        MNE-sample-data/subjects/sample/surf/lh.pial
        MNE-sample-data/subjects/sample/surf/lh.seghead
        MNE-sample-data/subjects/sample/mri/T1.mgz
        MNE-sample-data/subjects/sample/mri/orig.mgz
        MNE-sample-data/subjects/sample/mri/transforms/talairach.xfm)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_analyze_core.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_analyze_core)
target_compile_definitions(${PROJECT_NAME} PRIVATE DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
