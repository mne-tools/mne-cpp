# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(mne_mri LANGUAGES CXX)

set(SOURCES
    mri_volume.cpp
    mri_deface.cpp
    mgh_reader.cpp
    nifti_reader.cpp
    freesurfer_cor_reader.cpp
    cor_fiff_writer.cpp
    mri_slicer.cpp
    kspace_reconstruction.cpp
)

set(PRIVATE_HEADERS
)

set(HEADERS
    mri.h
    mri_global.h
    mri_types.h
    mri_volume.h
    mri_deface.h
    mgh_reader.h
    nifti_reader.h
    freesurfer_cor_reader.h
    cor_fiff_writer.h
    mri_slicer.h
    kspace_reconstruction.h
)

add_library(${PROJECT_NAME} ${SOURCES} ${HEADERS} ${PRIVATE_HEADERS})
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/MneWarnings.cmake)
mne_warn_on_narrowing(${PROJECT_NAME})

target_include_directories(${PROJECT_NAME} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..> $<INSTALL_INTERFACE:include>)

set(MNE_LIBS_REQUIRED
    mne_base
    mne_math
    mne_io
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    ${MNE_LIBS_REQUIRED}
    Eigen3::Eigen
)

target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_MRI_LIBRARY)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

install(TARGETS ${PROJECT_NAME} ${MNE_CPP_EXPORT_SET}
    RUNTIME DESTINATION bin COMPONENT ${PROJECT_NAME}
    LIBRARY DESTINATION lib COMPONENT ${PROJECT_NAME}
    ARCHIVE DESTINATION lib COMPONENT ${PROJECT_NAME}_sdk
)

# Install public headers for SDK
foreach(_header ${HEADERS})
    get_filename_component(_dir "${_header}" DIRECTORY)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/${_header}"
        DESTINATION include/mne/mri/${_dir}
        COMPONENT ${PROJECT_NAME}_sdk
    )
endforeach()
