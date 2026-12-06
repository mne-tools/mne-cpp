# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_cortical_surface_stc LANGUAGES CXX)

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(QT_REQUIRED_COMPONENTS Core Widgets Test)
find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS ${QT_REQUIRED_COMPONENTS})
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS ${QT_REQUIRED_COMPONENTS})

# The cortical_surface plugin is only built when mne_viz_qt is available;
# silently skip this test otherwise (e.g. WASM).
enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS unit gui
    TIMEOUT 60
    REQUIRES_TARGETS analyze_cortical_surface)
if(MNE_TEST_SKIPPED)
    return()
endif()

set(SOURCES
    test_cortical_surface_stc.cpp
)

if(${QT_VERSION_MAJOR} GREATER_EQUAL 6)
    qt_add_executable(${PROJECT_NAME} MANUAL_FINALIZATION ${SOURCES})
else()
    add_executable(${PROJECT_NAME} ${SOURCES})
endif()

set(QT_REQUIRED_COMPONENT_LIBS ${QT_REQUIRED_COMPONENTS})
list(TRANSFORM QT_REQUIRED_COMPONENT_LIBS PREPEND "Qt${QT_VERSION_MAJOR}::")

target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_SOURCE_DIR}/src
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    ${QT_REQUIRED_COMPONENT_LIBS}
    analyze_cortical_surface
    anShared
    mne_viz_qt
    mne_inv
    mne_fs
    mne_fwd
    mne_io
    mne_base
    mne_math
    Eigen3::Eigen
)

set_target_properties(${PROJECT_NAME} PROPERTIES
    WIN32_EXECUTABLE FALSE
    MACOSX_BUNDLE FALSE
    FOLDER "tests"
)

if(QT_VERSION_MAJOR EQUAL 6)
    qt_finalize_executable(${PROJECT_NAME})
endif()

# analyze_cortical_surface is an mne_analyze plugin that is built into
# out/<config>/bin/mne_analyze_plugins, not next to the test binary. The CI
# test runner launches the test executable directly (not through CTest), so the
# CTest ENVIRONMENT property below is not honoured in that path; on Windows the
# loader then fails with STATUS_DLL_NOT_FOUND. Copy the plugin next to the test
# binary so the loader resolves it regardless of how the test is launched. Both cortical-surface tests share
# one copy step: two parallel copies of the same file into the same folder fail now and then.
if(NOT TARGET analyze_cortical_surface_beside_tests)
    add_custom_target(analyze_cortical_surface_beside_tests
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:${PROJECT_NAME}>
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:analyze_cortical_surface>
            $<TARGET_FILE_DIR:${PROJECT_NAME}>/$<TARGET_FILE_NAME:analyze_cortical_surface>
        DEPENDS analyze_cortical_surface)
endif()
add_dependencies(${PROJECT_NAME} analyze_cortical_surface_beside_tests)


# Ensure the dynamically-loaded plugin lib and shared libs are resolvable at test time.
# In this build layout shared libs live under <repo>/out/<config>/lib and analyze plugins
# under <repo>/out/<config>/bin/mne_analyze_plugins.
set(_repo_lib_dir   "${CMAKE_SOURCE_DIR}/out/${CMAKE_BUILD_TYPE}/lib")
set(_repo_plugins   "${CMAKE_SOURCE_DIR}/out/${CMAKE_BUILD_TYPE}/bin/mne_analyze_plugins")
if(APPLE)
    set_property(TEST ${PROJECT_NAME} APPEND PROPERTY
        ENVIRONMENT "DYLD_LIBRARY_PATH=${_repo_lib_dir}:${_repo_plugins}"
    )
elseif(UNIX)
    set_property(TEST ${PROJECT_NAME} APPEND PROPERTY
        ENVIRONMENT "LD_LIBRARY_PATH=${_repo_lib_dir}:${_repo_plugins}"
    )
endif()

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
