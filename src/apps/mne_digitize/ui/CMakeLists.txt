# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# The window of MNE Digitize: drawn entirely by mne_viz on the shared application frame (D49) - the head in 3-D, the
# next point and the list of points. No Qt and no SDL: mne_digitize shows it in the backend chosen with --backend (qt or
# sdl), or serves it headless.
cmake_minimum_required(VERSION 3.14)
project(mne_digitize_ui LANGUAGES CXX)

set(SOURCES
    digitize_scene.cpp
    digitize_views.cpp
    digitize_window.cpp
)

set(HEADERS
    digitize_scene.h
    digitize_views.h
    digitize_window.h
)

add_library(${PROJECT_NAME} STATIC ${SOURCES} ${HEADERS})
target_include_directories(${PROJECT_NAME} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(${PROJECT_NAME} PUBLIC
    mne_digitize_core
    mne_viz
    mne_engine
    mne_fwd
    mne_base
    Eigen3::Eigen)
set_target_properties(${PROJECT_NAME} PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PUBLIC STATICBUILD)
endif()
