# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_tool_forward_surface LANGUAGES CXX)

set(CMAKE_AUTOMOC ON)

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Core Test)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Test)

set(SOURCES
    test_tool_forward_surface.cpp
)

if(${QT_VERSION_MAJOR} GREATER_EQUAL 6)
    qt_add_executable(${PROJECT_NAME} MANUAL_FINALIZATION ${SOURCES})
else()
    add_executable(${PROJECT_NAME} ${SOURCES})
endif()

target_link_libraries(${PROJECT_NAME} PRIVATE
    Qt${QT_VERSION_MAJOR}::Core
    Qt${QT_VERSION_MAJOR}::Test
    mne_mne
    mne_fwd
    mne_io
    mne_fs
    mne_base
    mne_math
    Eigen3::Eigen
)

set(TOOLS
    mne_fit_sphere_to_surf
    mne_make_morph_maps
    mne_morph_labels
    mne_volume_source_space
    mne_forward_solution
    mne_average_forward_solutions
)
foreach(tool IN LISTS TOOLS)
    if(TARGET ${tool})
        add_dependencies(${PROJECT_NAME} ${tool})
    endif()
endforeach()

target_compile_definitions(${PROJECT_NAME} PRIVATE DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(QT_VERSION_MAJOR EQUAL 6)
    qt_finalize_executable(${PROJECT_NAME})
endif()

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 120
    REQUIRES_TARGETS ${TOOLS})
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
