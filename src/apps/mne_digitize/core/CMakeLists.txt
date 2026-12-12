# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# The Qt-free core of MNE Digitize (D59): the session with its digitizer (a Polhemus Fastrak through polhemus:// or a
# simulated one), the montages and head surfaces, and the digitize.* commands, shared by the window (mne_digitize),
# agents and MNE Scan's Digitize step. No toolkit and no window.
cmake_minimum_required(VERSION 3.14)
project(mne_digitize_core LANGUAGES CXX)

set(SOURCES
    digitize_commands.cpp
    digitize_session.cpp
    digitize_templates.cpp
)

set(HEADERS
    digitize_commands.h
    digitize_session.h
    digitize_templates.h
)

add_library(${PROJECT_NAME} STATIC ${SOURCES} ${HEADERS})
target_include_directories(${PROJECT_NAME} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(${PROJECT_NAME} PUBLIC
    mne_engine
    mne_acq_fiff
    mne_acq
    mne_channels
    mne_fwd
    mne_io
    mne_core
    mne_base
    Eigen3::Eigen)
set_target_properties(${PROJECT_NAME} PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PUBLIC STATICBUILD)
endif()
