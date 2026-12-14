# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2022-2026 MNE-CPP Authors
#   Gabriel Motta <gabrielbenmotta@gmail.com>
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(mne_fwd LANGUAGES CXX)

set(SOURCES
    field_map.cpp
    forward.cpp
    forward_cluster_info.cpp
    bem/bem_coil_solution.cpp
    bem/bem_model_setup.cpp
    bem/bem_surface.cpp
    bem/bem_surface_set.cpp
    bem/conductor_model.cpp
    bem/eeg_sphere_layer.cpp
    bem/eeg_sphere_model.cpp
    bem/eeg_sphere_model_set.cpp
    compute/sensor_coil.cpp
    compute/sensor_coil_set.cpp
    compute/forward_compensator.cpp
    compute/forward_solver.cpp
    compute/forward_solver_settings.cpp
    source_space/nearest_source.cpp
    source_space/source_patch.cpp
    source_space/source_space.cpp
    source_space/source_space_hemisphere.cpp
    source_space/source_space_setup.cpp
    source_space/source_spaces.cpp
    source_space/label_adjacency.cpp
    surface/coregistration.cpp
    surface/head_to_mri_fit.cpp
    surface/morph_map.cpp
    surface/mesh_surface.cpp
    surface/surface_or_volume.cpp
    surface/surface_projector.cpp
    surface/mesh_triangle.cpp
)

set(HEADERS
    fwd.h
    fwd_global.h
    field_map.h
    forward.h
    forward_cluster_info.h
    fwd_types.h
    bem/bem_coil_solution.h
    bem/bem_model_setup.h
    bem/bem_surface.h
    bem/bem_surface_set.h
    bem/conductor_model.h
    bem/eeg_sphere_layer.h
    bem/eeg_sphere_model.h
    bem/eeg_sphere_model_set.h
    compute/sensor_coil.h
    compute/sensor_coil_set.h
    compute/forward_compensator.h
    compute/forward_solver.h
    compute/forward_solver_settings.h
    source_space/nearest_source.h
    source_space/source_patch.h
    source_space/source_space.h
    source_space/source_space_hemisphere.h
    source_space/label_adjacency.h
    source_space/source_space_setup.h
    source_space/source_spaces.h
    surface/coregistration.h
    surface/head_to_mri_fit.h
    surface/morph_map.h
    surface/mesh_surface.h
    surface/surface_or_volume.h
    surface/surface_projector.h
    surface/mesh_triangle.h
)

add_library(${PROJECT_NAME} ${SOURCES} ${HEADERS})

target_include_directories(${PROJECT_NAME} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..> $<INSTALL_INTERFACE:include>)

set(MNE_LIBS_REQUIRED 
    mne_base
    mne_math
    mne_io
    mne_fs
    mne_mri
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    ${MNE_LIBS_REQUIRED}
    Eigen3::Eigen)

target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_FWD_LIBRARY)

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
        DESTINATION include/mne/fwd/${_dir}
        COMPONENT ${PROJECT_NAME}_sdk
    )
endforeach()

