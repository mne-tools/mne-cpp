# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_ml_ubm_probe LANGUAGES CXX)

add_executable(${PROJECT_NAME} test_ml_ubm_probe.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_ml mne_math mne_base)
if(BUILD_SHARED_LIBS)
    set(probe_source ../../libs/mne/ml/decoding/universal_brain_probe.cpp)
    mne_test_private_sources(${PROJECT_NAME} ${probe_source})
    if(WITH_CODE_COV)
        set_source_files_properties(${probe_source} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
    endif()
else()
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

mne_add_test(${PROJECT_NAME} LABELS unit TIMEOUT 60)
