# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(mne_acq_tool LANGUAGES CXX)

# The target is not called mne_acq: that name is the library.
add_executable(${PROJECT_NAME} main.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE mne_acq mne_network mne_acq_fiff mne_io mne_base Eigen3::Eigen)

set_target_properties(${PROJECT_NAME} PROPERTIES
    OUTPUT_NAME mne_acq
    MACOSX_BUNDLE FALSE
    WIN32_EXECUTABLE FALSE
)

# view (live traces) is drawn by mne_viz without a toolkit (acq_view.cpp) and shown in an SDL3 window through
# mne_viz_sdl, or, where that is not built, in a Qt window through mne_viz_qt, confined to acq_view_qt.cpp. Without
# either the other commands stay and view reports that it is unavailable.
if(TARGET mne_viz_sdl)
    target_sources(${PROJECT_NAME} PRIVATE acq_view.cpp acq_view.h acq_view_sdl.cpp)
    if(WITH_SDL_CODE_COV AND NOT WITH_CODE_COV AND NOT APPLE)
        set_source_files_properties(acq_view_sdl.cpp PROPERTIES COMPILE_OPTIONS "--coverage;-O1;-g" SKIP_PRECOMPILE_HEADERS ON)
        target_link_options(${PROJECT_NAME} PRIVATE --coverage)
    endif()
    target_link_libraries(${PROJECT_NAME} PRIVATE mne_viz_sdl mne_viz)
    target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_ACQ_VIEW)
elseif(TARGET mne_viz_qt)
    find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets)
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets)
    target_sources(${PROJECT_NAME} PRIVATE acq_view.cpp acq_view.h acq_view_qt.cpp)
    target_link_libraries(${PROJECT_NAME} PRIVATE Qt${QT_VERSION_MAJOR}::Widgets mne_viz_qt mne_viz)
    target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_ACQ_VIEW)
endif()

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

install(TARGETS ${PROJECT_NAME}
    BUNDLE DESTINATION . COMPONENT applications
    RUNTIME DESTINATION bin COMPONENT applications
    LIBRARY DESTINATION lib COMPONENT applications
)
