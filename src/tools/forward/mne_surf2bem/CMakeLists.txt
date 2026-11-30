# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(mne_surf2bem LANGUAGES CXX)

set(SOURCES
    main.cpp
    mne_surf2bem_settings.cpp
    surf2bem.cpp
    surfacechecks.cpp
)

set(HEADERS
    mne_surf2bem_settings.h
    surf2bem.h
    surfacechecks.h
)

add_executable(${PROJECT_NAME} ${SOURCES} ${HEADERS})

set(MNE_LIBS_REQUIRED
    mne_mne
    mne_fwd
    mne_io
    mne_fs
    mne_base
    mne_math
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    ${MNE_LIBS_REQUIRED}
    Eigen3::Eigen
)

set_target_properties(${PROJECT_NAME} PROPERTIES
    MACOSX_BUNDLE FALSE
    WIN32_EXECUTABLE FALSE
)

# Install
install(TARGETS ${PROJECT_NAME}
    BUNDLE DESTINATION . COMPONENT applications
    RUNTIME DESTINATION bin COMPONENT applications
    LIBRARY DESTINATION lib COMPONENT applications
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
