# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# The Qt-free core of MNE Browse: the recording in memory and its computations, each defined as MNE-Python's.
cmake_minimum_required(VERSION 3.14)
project(mne_browse_core LANGUAGES CXX)

set(SOURCES
    browse_sample_cache.cpp
    browse_session.cpp
    browse_ubm.cpp
)

set(HEADERS
    browse_sample_cache.h
    browse_session.h
)

add_library(${PROJECT_NAME} STATIC ${SOURCES} ${HEADERS})
target_include_directories(${PROJECT_NAME} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(${PROJECT_NAME} PUBLIC
    mne_channels
    mne_dsp
    mne_io
    mne_core
    mne_base
    Eigen3::Eigen)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_math)
if(TARGET mne_ml_onnx)
    # As in Analyze and Scan, the shared SDK keeps the frozen probe private.
    if(BUILD_SHARED_LIBS)
        target_sources(${PROJECT_NAME} PRIVATE ../../../libs/mne/ml/decoding/universal_brain_probe.cpp)
    endif()
    target_link_libraries(${PROJECT_NAME} PRIVATE mne_ml mne_ml_onnx)
    target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_BROWSE_HAS_ONNX)
endif()
set_target_properties(${PROJECT_NAME} PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PUBLIC STATICBUILD)
endif()
