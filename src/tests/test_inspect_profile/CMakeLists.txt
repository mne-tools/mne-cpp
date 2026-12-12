# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Qt-free: MNE Inspect as a profile of MNE Analyze (D62, T27.1) - the read-only registry and its structured refusals,
# the hand-over to MNE Analyze and MNE Browse, the view of each file kind, the command line and dropped files, the
# subject beside a file, the gold scheme and the viewer's window
cmake_minimum_required(VERSION 3.14)
project(test_inspect_profile LANGUAGES CXX)

enable_testing()
# The executable: its read-only registry, headless, its window in Qt and in SDL for a few frames, and files of the
# command line opened headless
mne_add_test(mne_inspect_registry COMMAND $<TARGET_FILE:mne_inspect> --registry-json LABELS unit TIMEOUT 120 REQUIRES_TARGETS mne_inspect)
mne_add_test(mne_inspect_headless COMMAND $<TARGET_FILE:mne_inspect> --headless --control --frames 20 LABELS unit TIMEOUT 120
             REQUIRES_TARGETS mne_inspect)
mne_add_test(mne_inspect_qt COMMAND $<TARGET_FILE:mne_inspect> --backend qt --frames 5 ENVIRONMENT QT_QPA_PLATFORM=offscreen
             LABELS unit TIMEOUT 120 REQUIRES_TARGETS mne_inspect mne_viz_qt)
mne_add_test(mne_inspect_sdl COMMAND $<TARGET_FILE:mne_inspect> --backend sdl --frames 5 ENVIRONMENT SDL_VIDEODRIVER=dummy
             LABELS unit TIMEOUT 120 REQUIRES_TARGETS mne_inspect mne_viz_sdl)
mne_add_test(mne_inspect_files
             COMMAND $<TARGET_FILE:mne_inspect> --headless --control --frames 20
                     ${CMAKE_SOURCE_DIR}/resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif
                     ${CMAKE_SOURCE_DIR}/resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif
             LABELS integration TIMEOUT 120 REQUIRES_TARGETS mne_inspect
             REQUIRES_DATA mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif)

mne_add_test(${PROJECT_NAME}
    LABELS unit
    TIMEOUT 300
    REQUIRES_TARGETS mne_inspect_profile
    REQUIRES_DATA
        mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif
        mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif
        MNE-sample-data/subjects/sample/surf/lh.pial
        MNE-sample-data/subjects/sample/surf/lh.inflated
        MNE-sample-data/subjects/sample/label/lh.aparc.annot)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_inspect_profile.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_inspect_profile)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
