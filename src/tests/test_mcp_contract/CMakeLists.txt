# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# The MCP contract of every application (D40, D50): each one started headless through mne_mcp, every command of its
# registry listed with its description and schema, run with the examples of the registry, refused with invalid
# parameters (a structured error with a hint, no change), undone and redone where it is undoable, its job cancelled,
# and agents observing a user's instance until the user grants them to act. One test per application, each with the
# time limit to itself: five times its longest run in CI (macOS, Windows and the coverage job on Linux, December 2026);
# MNE Analyze, which ran into its 900 s in the coverage job, has the longest there is. Its anatomy, forward and dipole
# jobs, which the contract cancels and runs to their end, are what takes long there (the anatomy takes 10 to 17 times as
# long in the coverage job as on macOS, e.g. test_fwd_anatomy_setup 289 s and 16.5 s); a split would have to compute
# them again in every part. The waits of a contract (an application's reply,
# app.job) end at the deadline of its TIMEOUT (test_deadline.h).
cmake_minimum_required(VERSION 3.14)
project(test_mcp_contract LANGUAGES CXX)

set(SAMPLE MNE-sample-data/MEG/sample)
mne_add_test(${PROJECT_NAME}_analyze
    COMMAND $<TARGET_FILE:${PROJECT_NAME}> analyze
    LABELS integration
    TIMEOUT 3600
    REQUIRES_TARGETS mne_mcp mne_analyze
    REQUIRES_DATA ${SAMPLE}/sample_audvis_raw.fif ${SAMPLE}/sample_audvis-ave.fif ${SAMPLE}/sample_audvis-meg-oct-6-meg-inv.fif
                  MNE-sample-data/subjects/sample/bem/sample-5120-bem-sol.fif MNE-sample-data/SSS/sss_cal_mgh.dat
                  mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif)
mne_add_test(${PROJECT_NAME}_anonymize
    COMMAND $<TARGET_FILE:${PROJECT_NAME}> anonymize
    LABELS integration
    TIMEOUT 600
    REQUIRES_TARGETS mne_mcp mne_anonymize_gui
    REQUIRES_DATA ${SAMPLE}/sample_audvis_raw.fif)
mne_add_test(${PROJECT_NAME}_browse
    COMMAND $<TARGET_FILE:${PROJECT_NAME}> browse
    LABELS integration
    TIMEOUT 1025
    REQUIRES_TARGETS mne_mcp mne_browse
    REQUIRES_DATA ${SAMPLE}/sample_audvis_raw.fif ${SAMPLE}/sample_audvis-ave.fif ${SAMPLE}/sample_audvis_ecg-proj.fif)
mne_add_test(${PROJECT_NAME}_inspect
    COMMAND $<TARGET_FILE:${PROJECT_NAME}> inspect
    LABELS integration
    TIMEOUT 1210
    REQUIRES_TARGETS mne_mcp mne_inspect
    REQUIRES_DATA ${SAMPLE}/sample_audvis_raw.fif ${SAMPLE}/sample_audvis-ave.fif ${SAMPLE}/sample_audvis-meg-oct-6-meg-inv.fif
                  mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif)
mne_add_test(${PROJECT_NAME}_digitize
    COMMAND $<TARGET_FILE:${PROJECT_NAME}> digitize
    LABELS integration
    TIMEOUT 605
    REQUIRES_TARGETS mne_mcp mne_digitize
    REQUIRES_DATA ${SAMPLE}/sample_audvis_raw.fif ${SAMPLE}/sample_audvis_raw-trans.fif MNE-sample-data/subjects/sample/bem/sample-head.fif)
mne_add_test(${PROJECT_NAME}_launcher
    COMMAND $<TARGET_FILE:${PROJECT_NAME}> launcher
    LABELS integration
    TIMEOUT 945
    REQUIRES_TARGETS mne_mcp mne_launcher_gui)
mne_add_test(${PROJECT_NAME}_scan
    COMMAND $<TARGET_FILE:${PROJECT_NAME}> scan
    LABELS integration
    TIMEOUT 720
    REQUIRES_TARGETS mne_mcp mne_scan
    REQUIRES_DATA ${SAMPLE}/sample_audvis_raw.fif ${SAMPLE}/sample_audvis_raw-trans.fif MNE-sample-data/subjects/sample/bem/sample-head.fif)
# Each test above is a visible skip without its application; the executable needs only the gateway
set(MNE_TEST_SKIPPED FALSE)
if(NOT TARGET mne_mcp)
    set(MNE_TEST_SKIPPED TRUE)
endif()
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_mcp_contract.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_engine mne_network mne_base)
# The sources of the applications, whose buttons, menus and keys run commands by id
get_filename_component(MNE_CONTRACT_APPS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../apps" ABSOLUTE)
target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_CONTRACT_APPS_DIR="${MNE_CONTRACT_APPS_DIR}")
# The test starts the gateway and the applications
add_dependencies(${PROJECT_NAME} mne_mcp)
foreach(target IN ITEMS mne_analyze mne_inspect mne_browse mne_anonymize_gui mne_digitize mne_launcher_gui mne_scan)
    if(TARGET ${target})
        add_dependencies(${PROJECT_NAME} ${target})
    endif()
endforeach()

set_target_properties(${PROJECT_NAME} PROPERTIES
    WIN32_EXECUTABLE FALSE
    MACOSX_BUNDLE FALSE)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
