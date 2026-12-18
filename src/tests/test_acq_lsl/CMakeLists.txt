# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_acq_lsl LANGUAGES CXX)

# SharedLibrary is private to mne_acq, so the test compiles it to load liblsl as the reference implementation
add_executable(${PROJECT_NAME} test_acq_lsl.cpp)
mne_test_private_sources(${PROJECT_NAME}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../libs/mne/acq/detail/shared_library.cpp
)

target_link_libraries(${PROJECT_NAME} PRIVATE mne_acq mne_base ${CMAKE_DL_LIBS})

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

set_target_properties(${PROJECT_NAME} PROPERTIES WIN32_EXECUTABLE FALSE MACOSX_BUNDLE FALSE)

mne_add_test(${PROJECT_NAME}
    LABELS unit
    TIMEOUT 300)
set_tests_properties(${PROJECT_NAME} PROPERTIES RUN_SERIAL TRUE)
