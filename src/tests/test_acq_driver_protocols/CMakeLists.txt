# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_acq_driver_protocols LANGUAGES CXX)

# Exercise the Windows drivers' portable protocol code without loading a driver or opening a device.
add_executable(${PROJECT_NAME} test_acq_driver_protocols.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_acq)
# The driver templates are instantiated here with scripted I/O, not by the Linux acquisition library.
if(WITH_CODE_COV)
    target_compile_options(${PROJECT_NAME} PRIVATE --coverage -O1 -g)
    target_link_options(${PROJECT_NAME} PRIVATE --coverage)
endif()
set_target_properties(${PROJECT_NAME} PROPERTIES WIN32_EXECUTABLE FALSE MACOSX_BUNDLE FALSE)

mne_add_test(${PROJECT_NAME}
    LABELS unit
    TIMEOUT 30)
