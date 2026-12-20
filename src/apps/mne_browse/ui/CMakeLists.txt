# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# The commands, window and views of MNE Browse: drawn entirely by mne_viz on the shared application frame, no Qt and no
# SDL; mne_browse shows them in the backend chosen with --backend (qt or sdl) or serves them headless.
cmake_minimum_required(VERSION 3.14)
project(mne_browse_ui LANGUAGES CXX)

set(SOURCES
    browse_analysis.cpp
    browse_commands.cpp
    browse_filter_step.cpp
    browse_views.cpp
    browse_window.cpp
)

set(HEADERS
    browse_analysis.h
    browse_commands.h
    browse_filter_step.h
    browse_views.h
    browse_window.h
)

add_library(${PROJECT_NAME} STATIC ${SOURCES} ${HEADERS})
target_include_directories(${PROJECT_NAME} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# The application icon, compiled in: the brand mark of the window needs no resource file
mne_embed_resource(${PROJECT_NAME} FILE ${CMAKE_CURRENT_SOURCE_DIR}/../Resources/Images/ApplicationIcons/icon_browse_256x256.png
                   FUNCTION mne::browse_icon_png)
target_link_libraries(${PROJECT_NAME} PUBLIC
    mne_browse_core
    mne_viz
    mne_engine
    mne_io
    mne_core
    mne_base
    Eigen3::Eigen)
set_target_properties(${PROJECT_NAME} PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PUBLIC STATICBUILD)
endif()
