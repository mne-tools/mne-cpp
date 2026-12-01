# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2022-2026 MNE-CPP Authors
#   Gabriel Motta <gabrielbenmotta@gmail.com>
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(mne_fwd LANGUAGES CXX)

set(SOURCES
    compute_fwd/compute_fwd.cpp
    compute_fwd/compute_fwd_settings.cpp
    fwd_bem_model.cpp
    fwd_bem_solution.cpp
    fwd_coil.cpp
    fwd_coil_set.cpp
    fwd_comp_data.cpp
    fwd_eeg_sphere_layer.cpp
    fwd_eeg_sphere_model.cpp
    fwd_eeg_sphere_model_set.cpp
    fwd_field_map.cpp
    fwd_thread_arg.cpp
    fwd_ctf_comp_data_set.cpp
    fwd_ctf_comp_data.cpp
    fwd_named_matrix.cpp
    fwd_msh_display_surface_set.cpp
    fwd_msh_display_surface.cpp
    fwd_msh_light.cpp
    fwd_msh_light_set.cpp
    fwd_msh_eyes.cpp
    fwd_surface_patch.cpp
    fwd_bem.cpp
    fwd_bem_surface.cpp
    fwd_project_to_surface.cpp
    fwd_icp.cpp
    fwd_solution.cpp
    fwd_source_spaces.cpp
    fwd_source_space.cpp
    fwd_hemisphere.cpp
    fwd_surface.cpp
    fwd_surface_or_volume.cpp
    fwd_nearest.cpp
    fwd_patch_info.cpp
    fwd_proj_data.cpp
    fwd_filter_thread_arg.cpp
    fwd_triangle.cpp
    fwd_morph_map.cpp
    fwd_vol_geom.cpp
    fwd_cluster_info.cpp
)

set(HEADERS
    fwd.h
    fwd_global.h
    compute_fwd/compute_fwd.h
    compute_fwd/compute_fwd_settings.h
    fwd_bem_model.h
    fwd_bem_solution.h
    fwd_coil.h
    fwd_field_map.h
    fwd_coil_set.h
    fwd_comp_data.h
    fwd_eeg_sphere_layer.h
    fwd_eeg_sphere_model.h
    fwd_eeg_sphere_model_set.h
    fwd_thread_arg.h
    fwd_types.h
    fwd_ctf_comp_data_set.h
    fwd_ctf_comp_data.h
    fwd_named_matrix.h
    fwd_msh_display_surface_set.h
    fwd_msh_display_surface.h
    fwd_msh_color_scale_def.h
    fwd_msh_picked.h
    fwd_msh_light.h
    fwd_msh_light_set.h
    fwd_msh_eyes.h
    fwd_surface_patch.h
    fwd_bem.h
    fwd_bem_surface.h
    fwd_project_to_surface.h
    fwd_icp.h
    fwd_solution.h
    fwd_source_spaces.h
    fwd_source_space.h
    fwd_hemisphere.h
    fwd_surface.h
    fwd_surface_or_volume.h
    fwd_nearest.h
    fwd_patch_info.h
    fwd_proj_data.h
    fwd_filter_thread_arg.h
    fwd_triangle.h
    fwd_morph_map.h
    fwd_mgh_tag.h
    fwd_mgh_tag_group.h
    fwd_vol_geom.h
    fwd_cluster_info.h
)

add_library(${PROJECT_NAME} ${SOURCES} ${HEADERS})

target_include_directories(${PROJECT_NAME} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..> $<INSTALL_INTERFACE:include>)

set(MNE_LIBS_REQUIRED 
    mne_base
    mne_math
    mne_io
    mne_fs
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    ${MNE_LIBS_REQUIRED}
    Eigen3::Eigen)

target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_FWD_LIBRARY)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

install(TARGETS ${PROJECT_NAME} ${MNE_CPP_EXPORT_SET}
    RUNTIME DESTINATION bin COMPONENT runtime
    LIBRARY DESTINATION lib COMPONENT runtime
    ARCHIVE DESTINATION lib COMPONENT sdk
)

# Install public headers for SDK
foreach(_header ${HEADERS})
    get_filename_component(_dir "${_header}" DIRECTORY)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/${_header}"
        DESTINATION include/mne/fwd/${_dir}
        COMPONENT sdk
    )
endforeach()

