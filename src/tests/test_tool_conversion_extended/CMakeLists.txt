# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_tool_conversion_extended LANGUAGES CXX)

if(WITH_CODE_COV)
  add_compile_options("--coverage" "-O1" "-g")
  add_link_options("--coverage")
endif()

set(SOURCES
    test_tool_conversion_extended.cpp
)

add_executable(${PROJECT_NAME} ${SOURCES})

target_link_libraries(${PROJECT_NAME} PRIVATE
    mne_base
    mne_core
    mne_io
    Eigen3::Eigen
)

# The tool tests run the built conversion tools
foreach(CLI_TOOL IN ITEMS
    mne_convert_ctf_markers
    mne_convert_lspcov
    mne_ctf2fiff
    mne_ctf_dig2fiff
    mne_epochs2mat
    mne_kit2fiff
    mne_make_cor_set
    mne_raw2mat
    mne_tufts2fiff
)
    if(TARGET ${CLI_TOOL})
        add_dependencies(${PROJECT_NAME} ${CLI_TOOL})
    endif()
endforeach()

set_target_properties(${PROJECT_NAME} PROPERTIES
    WIN32_EXECUTABLE FALSE
    MACOSX_BUNDLE FALSE
)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS unit parity
    TIMEOUT 120)
target_compile_definitions(${PROJECT_NAME} PRIVATE TOOL_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
