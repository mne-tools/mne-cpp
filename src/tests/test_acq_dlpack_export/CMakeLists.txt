# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_acq_dlpack_export LANGUAGES CXX)

# The library a NumPy consumer loads with ctypes; the test links it as well. It needs a shared mne_acq: a static
# build (without position-independent code) has no such consumer, so the test is reported as skipped there.
get_target_property(ACQ_LIBRARY_TYPE mne_acq TYPE)
if(NOT ACQ_LIBRARY_TYPE STREQUAL "STATIC_LIBRARY")
    add_library(dlpack_export_probe SHARED dlpack_export_probe.cpp)
    target_include_directories(dlpack_export_probe PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../../3rdparty/dlpack/include)
    target_link_libraries(dlpack_export_probe PUBLIC mne_acq)
    # Next to mne_acq, where the tests' rpath (../lib) finds it; Windows DLLs already land next to the test.
    set_target_properties(dlpack_export_probe PROPERTIES LIBRARY_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:mne_acq>")
    # Python loads the probe, so the tests' executable-relative rpath does not apply; mne_acq sits next to it.
    if(APPLE)
        set_target_properties(dlpack_export_probe PROPERTIES INSTALL_RPATH "@loader_path")
    elseif(UNIX)
        set_target_properties(dlpack_export_probe PROPERTIES INSTALL_RPATH "\$ORIGIN")
    endif()
endif()

mne_add_test(${PROJECT_NAME}
    LABELS unit
    TIMEOUT 300
    REQUIRES_TARGETS dlpack_export_probe)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_acq_dlpack_export.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE dlpack_export_probe mne_acq mne_base)
target_compile_definitions(${PROJECT_NAME} PRIVATE DLPACK_EXPORT_PROBE_PATH="$<TARGET_FILE:dlpack_export_probe>"
                                                   ACQ_LIBRARY_DIR="$<TARGET_FILE_DIR:mne_acq>")

set_target_properties(${PROJECT_NAME} PROPERTIES WIN32_EXECUTABLE FALSE MACOSX_BUNDLE FALSE)
