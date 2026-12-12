# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Tests mne_mcp, the MCP gateway, over stdio: against fake applications, the MNE Scan service, the command-line tools
# (with mne_mcp_fake_tool, a tool that reports progress) and ex_viz_application started on demand.
cmake_minimum_required(VERSION 3.14)
project(test_mne_mcp LANGUAGES CXX)

mne_add_test(${PROJECT_NAME}
    LABELS integration
    TIMEOUT 600
    REQUIRES_TARGETS mne_mcp)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_mne_mcp.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
    mne_base
    mne_connectivity
    mne_core
    mne_dsp
    mne_engine
    mne_fs
    mne_fwd
    mne_inv
    mne_io
    mne_ml
    mne_mna
    mne_mri
    mne_pybridge)

# A command-line tool that describes itself, reports progress and writes a file, next to the test (Qt-free)
add_executable(mne_mcp_fake_tool mcp_fake_tool.cpp)
target_link_libraries(mne_mcp_fake_tool PRIVATE mne_base)
set_target_properties(mne_mcp_fake_tool PROPERTIES WIN32_EXECUTABLE FALSE MACOSX_BUNDLE FALSE)
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(mne_mcp_fake_tool PRIVATE STATICBUILD)
endif()

# The test runs the gateway, the tools next to it, the fake tool, ex_viz_application on demand and, for the agent
# session, the MNE Scan service
add_dependencies(${PROJECT_NAME} mne_mcp mne_mcp_fake_tool)
foreach(target IN ITEMS mne_scan ex_viz_application mne_list_proj mne_evoked_data_summary mne_show_fiff mne_sensor_locations)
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

