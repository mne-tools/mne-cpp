# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# The embedded build of D21 and AC-T2.1-4: mne_base, mne_network and mne_acq as static libraries without
# exceptions and RTTI, without Qt and without the rest of MNE-CPP, and a program that uses their headers (the
# thread pool's parallel loops, Expected, a socket, a synthetic acquisition stream) under the same flags. Eigen,
# which mne_acq uses inside, is taken from src/3rdparty/eigen or Eigen3_DIR. Usage:
#   cmake -S scripts/ci/embedded -B build-embedded && cmake --build build-embedded && ctest --test-dir build-embedded
cmake_minimum_required(VERSION 3.21)
project(mne_embedded LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(BUILD_SHARED_LIBS OFF)

if(MSVC)
    add_compile_options(/EHs-c- /GR- /D_HAS_EXCEPTIONS=0)
else()
    add_compile_options(-fno-exceptions -fno-rtti)
endif()

get_filename_component(MNE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
find_package(Eigen3 REQUIRED NO_MODULE PATHS "${MNE_ROOT}/src/3rdparty/eigen")
foreach(_lib base network acq)
    add_subdirectory("${MNE_ROOT}/src/libs/mne/${_lib}" "lib_${_lib}")
endforeach()

add_executable(embedded_program embedded_program.cpp)
target_link_libraries(embedded_program PRIVATE mne_acq mne_base mne_network)

enable_testing()
add_test(NAME embedded_program COMMAND embedded_program)
