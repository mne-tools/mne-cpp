# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# The window of the new MNE Scan (D37): drawn entirely by mne_viz's workbench, a client of the acquisition service.
# No Qt and no SDL: mne_scan shows it in a viz::WorkbenchHost of the backend chosen with --backend (qt or sdl).
cmake_minimum_required(VERSION 3.14)
project(mne_scan_ui LANGUAGES CXX)

set(SOURCES
    scan_command_model.cpp
    scan_live_data.cpp
    scan_modality_views.cpp
    scan_panels.cpp
    scan_service_link.cpp
    scan_signal_views.cpp
    scan_source_view.cpp
    scan_view.cpp
    scan_window.cpp
    scan_window_digitize.cpp
    scan_window_host.cpp
    scan_window_panels.cpp
    scan_window_views.cpp
)

set(HEADERS
    scan_command_model.h
    scan_live_data.h
    scan_modality_views.h
    scan_panels.h
    scan_service_link.h
    scan_signal_views.h
    scan_source_view.h
    scan_view.h
    scan_window.h
    scan_window_host.h
    scan_window_private.h
)

add_library(${PROJECT_NAME} STATIC ${SOURCES} ${HEADERS})
target_include_directories(${PROJECT_NAME} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(${PROJECT_NAME} PUBLIC
    mne_scan_core
    mne_digitize_ui
    mne_viz
    mne_io
    mne_core
    mne_engine
    mne_base
    Eigen3::Eigen)
set_target_properties(${PROJECT_NAME} PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PUBLIC STATICBUILD)
endif()
