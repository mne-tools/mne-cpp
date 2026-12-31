# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# A downstream project that uses an installed MNE-CPP SDK through find_package, as an application would:
#   cmake -S scripts/ci/sdk_consumer -B consumer -DCMAKE_PREFIX_PATH="<sdk prefix>"
#   cmake --build consumer && ctest --test-dir consumer
# It needs no Qt: the components it uses are Qt-free, also in an SDK built with Qt.
#
# MNE_CONSUMER_COMPONENTS selects what it uses, so that each SDK profile (scripts/packaging/sdk_profiles.json, whose
# "consumer" entries list them) is tested with its own components. A single math or acq request tests that
# component in isolation, without discovering Eigen through another library.

cmake_minimum_required(VERSION 3.21)
project(mne_cpp_sdk_consumer LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(MNE_CONSUMER_COMPONENTS "core;io;dsp;acq" CACHE STRING "SDK profile components, or math or acq alone")
if(MNE_CONSUMER_COMPONENTS MATCHES "^(math|acq)$")
    set(_native ${MNE_CONSUMER_COMPONENTS})
    set(CMAKE_DISABLE_FIND_PACKAGE_Eigen3 ON)
    find_package(MNE-CPP 3.0 REQUIRED COMPONENTS ${_native})
    if(TARGET Eigen3::Eigen)
        message(FATAL_ERROR "The ${_native} SDK must not require Eigen")
    endif()
    add_executable(sdk_consumer ${_native}.cpp)
    target_link_libraries(sdk_consumer PRIVATE MNE-CPP::${_native})
    enable_testing()
    add_test(NAME sdk_${_native}_native COMMAND sdk_consumer)
    if(WIN32)
        set_tests_properties(sdk_${_native}_native PROPERTIES ENVIRONMENT
            "PATH=$<TARGET_FILE_DIR:MNE-CPP::${_native}>\\;$ENV{PATH}")
    endif()
    return()
endif()

set(_components core io ${MNE_CONSUMER_COMPONENTS})
list(REMOVE_DUPLICATES _components)
foreach(_c IN LISTS _components)
    if(NOT _c MATCHES "^(core|io|acq|dsp|inv)$")
        message(FATAL_ERROR "MNE_CONSUMER_COMPONENTS: the consumer has no use for '${_c}'")
    endif()
endforeach()

find_package(MNE-CPP 3.0 REQUIRED COMPONENTS ${_components})

# Qt-free components must not pull in Qt.
foreach(_qt Qt6::Core Qt5::Core)
    if(TARGET ${_qt})
        message(FATAL_ERROR "find_package(MNE-CPP COMPONENTS ${_components}) found ${_qt}")
    endif()
endforeach()

add_executable(sdk_consumer main.cpp)
if("dsp" IN_LIST _components)
    target_link_libraries(sdk_consumer PRIVATE MNE-CPP::math)
endif()
foreach(_c IN LISTS _components)
    string(TOUPPER ${_c} _upper)
    target_link_libraries(sdk_consumer PRIVATE MNE-CPP::${_c})
    target_compile_definitions(sdk_consumer PRIVATE MNE_CONSUMER_${_upper})
endforeach()
message(STATUS "sdk_consumer uses MNE-CPP ${MNE-CPP_VERSION} components: ${_components}")

enable_testing()
add_test(NAME sdk_consumer COMMAND sdk_consumer)
if(WIN32)
    # Windows has no RPATH: the SDK's DLLs must be on the PATH.
    set_tests_properties(sdk_consumer PROPERTIES ENVIRONMENT
        "PATH=$<TARGET_FILE_DIR:MNE-CPP::io>\\;$ENV{PATH}")
endif()
