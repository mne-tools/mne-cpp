# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_mne_acq_soak LANGUAGES CXX)

set(CMAKE_AUTOMOC ON)

set(QT_REQUIRED_COMPONENTS Core Test)
find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS ${QT_REQUIRED_COMPONENTS})
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS ${QT_REQUIRED_COMPONENTS})

if(${QT_VERSION_MAJOR} GREATER_EQUAL 6)
    qt_add_executable(${PROJECT_NAME} MANUAL_FINALIZATION test_mne_acq_soak.cpp)
else()
    add_executable(${PROJECT_NAME} test_mne_acq_soak.cpp)
endif()

target_link_libraries(${PROJECT_NAME} PRIVATE
    Qt${QT_VERSION_MAJOR}::Core
    Qt${QT_VERSION_MAJOR}::Test)

set_target_properties(${PROJECT_NAME} PROPERTIES WIN32_EXECUTABLE FALSE MACOSX_BUNDLE FALSE)

if(QT_VERSION_MAJOR EQUAL 6)
    qt_finalize_executable(${PROJECT_NAME})
endif()

if(TARGET mne_acq_bench)
    add_dependencies(${PROJECT_NAME} mne_acq_bench)
endif()

# About 30 s of paced runs (a loaded runner may take several times as long); serial, so the lsl:// run's discovery and the pacing share the machine with no other test
mne_add_test(${PROJECT_NAME}
    LABELS integration
    TIMEOUT 900)
set_tests_properties(${PROJECT_NAME} PROPERTIES RUN_SERIAL TRUE)
