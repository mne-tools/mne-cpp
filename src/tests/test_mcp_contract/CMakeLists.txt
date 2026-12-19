# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# The MCP contract of every application (D40, D50): each one started headless through mne_mcp, every command of its
# registry listed with its description and schema, run with the examples of the registry, refused with invalid
# parameters (a structured error with a hint, no change), undone and redone where it is undoable, its job cancelled,
# and agents observing a user's instance until the user grants them to act. One test per application, each with the
# time limit to itself.
cmake_minimum_required(VERSION 3.14)
project(test_mcp_contract LANGUAGES CXX)

set(SAMPLE MNE-sample-data/MEG/sample)
mne_add_test(${PROJECT_NAME}_anonymize
    COMMAND $<TARGET_FILE:${PROJECT_NAME}> anonymize
    LABELS integration
    TIMEOUT 600
    REQUIRES_TARGETS mne_mcp mne_anonymize_gui
    REQUIRES_DATA ${SAMPLE}/sample_audvis_raw.fif)
mne_add_test(${PROJECT_NAME}_browse
    COMMAND $<TARGET_FILE:${PROJECT_NAME}> browse
    LABELS integration
    TIMEOUT 600
    REQUIRES_TARGETS mne_mcp mne_browse
    REQUIRES_DATA ${SAMPLE}/sample_audvis_raw.fif ${SAMPLE}/sample_audvis-ave.fif ${SAMPLE}/sample_audvis_ecg-proj.fif)
mne_add_test(${PROJECT_NAME}_digitize
    COMMAND $<TARGET_FILE:${PROJECT_NAME}> digitize
    LABELS integration
    TIMEOUT 600
    REQUIRES_TARGETS mne_mcp mne_digitize
    REQUIRES_DATA ${SAMPLE}/sample_audvis_raw.fif ${SAMPLE}/sample_audvis_raw-trans.fif MNE-sample-data/subjects/sample/bem/sample-head.fif)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_mcp_contract.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_engine mne_base)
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
