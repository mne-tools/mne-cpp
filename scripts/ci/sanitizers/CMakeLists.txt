# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Builds mne_acq with its device sources (and mne_base and mne_network, which it links), its FIFF bridge
# mne_acq_fiff (with the FIFF and BIDS libraries it needs), every src/tests/test_acq_* test and the thread pool
# test with one sanitizer set, without the rest of MNE-CPP. Eigen is taken from src/3rdparty/eigen. Usage: cmake -S scripts/ci/sanitizers -B build-tsan -DMNE_SANITIZE=thread
cmake_minimum_required(VERSION 3.21)
project(mne_acq_sanitizers LANGUAGES CXX)

set(MNE_SANITIZE "address,undefined" CACHE STRING "Value passed to -fsanitize=")

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(BUILD_SHARED_LIBS OFF)

add_compile_options(-fsanitize=${MNE_SANITIZE} -fno-sanitize-recover=all -fno-omit-frame-pointer -g)
add_link_options(-fsanitize=${MNE_SANITIZE})

find_package(Qt6 REQUIRED COMPONENTS Core Test)

get_filename_component(MNE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
find_package(Eigen3 REQUIRED NO_MODULE PATHS "${MNE_ROOT}/src/3rdparty/eigen")
add_subdirectory("${MNE_ROOT}/src/libs/mne/acq" acq)
foreach(_lib base math channels core io acq/fiff network)
    add_subdirectory("${MNE_ROOT}/src/libs/mne/${_lib}" "lib_${_lib}")
endforeach()

enable_testing()
file(GLOB _acq_tests LIST_DIRECTORIES true "${MNE_ROOT}/src/tests/test_acq_*")
foreach(_dir ${_acq_tests})
    get_filename_component(_name "${_dir}" NAME)
    add_executable(${_name} "${_dir}/${_name}.cpp")
    if(_name STREQUAL "test_acq_fiff_recorder" OR _name STREQUAL "test_acq_fiff_replay")
        # mne_acq_fiff brings mne_acq and mne_io; listing them again duplicates the static archives.
        target_link_libraries(${_name} PRIVATE Qt6::Core Qt6::Test mne_acq_fiff Eigen3::Eigen)
        target_compile_definitions(${_name} PRIVATE ACQ_RECORDER_CHECK_SCRIPT="${_dir}/check_recording.py")
    elseif(_name STREQUAL "test_acq_fiff_head_digitization")
        target_link_libraries(${_name} PRIVATE mne_acq_fiff Eigen3::Eigen)
        target_compile_definitions(${_name} PRIVATE DATA_DIR="${_dir}/data" CHECK_SCRIPT="${_dir}/check_digitization.py")
    elseif(_name STREQUAL "test_acq_recording_session")
        target_link_libraries(${_name} PRIVATE mne_acq_fiff Eigen3::Eigen)
        target_compile_definitions(${_name} PRIVATE SESSION_CHECK_SCRIPT="${_dir}/check_session.py")
    elseif(_name STREQUAL "test_acq_stream_recorder")
        target_link_libraries(${_name} PRIVATE mne_acq_fiff Eigen3::Eigen)
        target_compile_definitions(${_name} PRIVATE STREAM_RECORDER_CHECK_SCRIPT="${_dir}/check_stream_recording.py")
    elseif(_name STREQUAL "test_acq_devices")
        # The stand-ins for the eego SDK and BrainFlow libraries the drivers load at run time
        target_link_libraries(${_name} PRIVATE Qt6::Core Qt6::Test mne_acq mne_base)
        add_library(eego_sdk_stub SHARED "${_dir}/eego_sdk_stub.cpp")
        set_target_properties(eego_sdk_stub PROPERTIES PREFIX "" OUTPUT_NAME "eego-SDK-stub")
        add_library(brainflow_stub SHARED "${_dir}/brainflow_stub.cpp")
        add_library(brainflow_stub_old SHARED "${_dir}/brainflow_stub.cpp")
        target_compile_definitions(brainflow_stub_old PRIVATE STUB_VERSION="4.9.2")
        add_dependencies(${_name} eego_sdk_stub brainflow_stub brainflow_stub_old)
        target_compile_definitions(${_name} PRIVATE EEGO_SDK_STUB="$<TARGET_FILE:eego_sdk_stub>"
                                                    BRAINFLOW_STUB="$<TARGET_FILE:brainflow_stub>"
                                                    BRAINFLOW_STUB_OLD="$<TARGET_FILE:brainflow_stub_old>"
                                                    BRAINFLOW_STREAM_SCRIPT="${_dir}/brainflow_stream.py")
    elseif(_name STREQUAL "test_acq_minimal_program")
        # Standard C++ only; mne_acq_fiff brings mne_acq
        target_link_libraries(${_name} PRIVATE mne_acq_fiff)
    else()
        target_link_libraries(${_name} PRIVATE Qt6::Core Qt6::Test mne_acq)
    endif()
    if(_name STREQUAL "test_acq_dlpack_export")
        # An instrumented probe cannot be loaded into an uninstrumented Python, so the NumPy round trip is skipped.
        target_sources(${_name} PRIVATE "${_dir}/dlpack_export_probe.cpp")
        target_include_directories(${_name} PRIVATE "${MNE_ROOT}/src/3rdparty/dlpack/include")
        target_compile_definitions(${_name} PRIVATE DLPACK_EXPORT_PROBE_PATH="" ACQ_LIBRARY_DIR="")
    endif()
    add_test(NAME ${_name} COMMAND ${_name})
endforeach()

# The real-time thread pool (T14.3). Its mutex lock counter stays out: it would replace the sanitizer's own
# pthread_mutex_lock interceptor, so the test checks allocations only.
add_executable(test_base_thread_pool "${MNE_ROOT}/src/tests/test_base_thread_pool/test_base_thread_pool.cpp")
target_link_libraries(test_base_thread_pool PRIVATE Qt6::Core Qt6::Test mne_base)
add_test(NAME test_base_thread_pool COMMAND test_base_thread_pool)
