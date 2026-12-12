# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_tool_screenshot_regression LANGUAGES CXX)

add_executable(${PROJECT_NAME} test_tool_screenshot_regression.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE
    mne_base)

target_compile_definitions(${PROJECT_NAME} PRIVATE
    MNE_SCREENSHOT_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/data")
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

set_target_properties(${PROJECT_NAME} PROPERTIES WIN32_EXECUTABLE FALSE MACOSX_BUNDLE FALSE)

if(TARGET mne_screenshot_regression)
    add_dependencies(${PROJECT_NAME} mne_screenshot_regression)
endif()

mne_add_test(${PROJECT_NAME}
    LABELS integration
    TIMEOUT 120)
