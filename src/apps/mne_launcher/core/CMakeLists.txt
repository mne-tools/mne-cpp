# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# The core of MNE Launcher's window and background process (T28.3, T28.4, D63): the catalog of the window, the session
# it works on, the environment (the person's folders or a root) and the background process without its tray icon. No
# toolkit and no window.
cmake_minimum_required(VERSION 3.14)
project(mne_launcher_core LANGUAGES CXX)

set(SOURCES
    launcher_catalog.cpp
    launcher_environment.cpp
    launcher_service.cpp
    launcher_session.cpp
)

set(HEADERS
    launcher_catalog.h
    launcher_environment.h
    launcher_service.h
    launcher_session.h
)

add_library(${PROJECT_NAME} STATIC ${SOURCES} ${HEADERS})
target_include_directories(${PROJECT_NAME} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(${PROJECT_NAME} PUBLIC mne_engine mne_base)
set_target_properties(${PROJECT_NAME} PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PUBLIC STATICBUILD)
endif()
