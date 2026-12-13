# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Qt-free: the library of MNE Inspect (D62, T27.2) on a BIDS dataset of three subjects written by MNE-CPP's BIDS writer
# from the test data - metadata equal to mne-bids, filters, the sidecar of flags, previews in the background and
# cached, and the inspect.library.* commands under the read-only admission of MNE Inspect
cmake_minimum_required(VERSION 3.14)
project(test_inspect_library LANGUAGES CXX)

enable_testing()

mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 600
    REQUIRES_TARGETS mne_inspect_profile mne_raw_to_bids
    REQUIRES_DATA
        mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif
        mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif
        mne-cpp-test-data/MEG/sample/test_hpiFit_raw.fif
        mne-cpp-test-data/EEG/test_reduced.edf
        mne-cpp-test-data/BIDS/sub-02/ses-01/eeg/sub-02_ses-01_task-rest_eeg.edf
        mne-cpp-test-data/BIDS/sub-01/ses-01/ieeg/sub-01_ses-01_task-rest_ieeg.vhdr
        mne-cpp-test-data/Result/parity/compute_raw_inverse/ref-lh.stc)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_inspect_library.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_inspect_profile)
# The dataset is written with MNE-CPP's BIDS writer through its tool, as the workflow scenario prepares it
target_compile_definitions(${PROJECT_NAME} PRIVATE DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data" RAW_TO_BIDS="$<TARGET_FILE:mne_raw_to_bids>")
add_dependencies(${PROJECT_NAME} mne_raw_to_bids)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
