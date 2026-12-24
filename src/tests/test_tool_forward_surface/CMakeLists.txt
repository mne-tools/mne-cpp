# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_tool_forward_surface LANGUAGES CXX)

set(SOURCES
    test_tool_forward_surface.cpp
)

add_executable(${PROJECT_NAME} ${SOURCES})

target_link_libraries(${PROJECT_NAME} PRIVATE
    mne_base
    mne_core
    mne_fs
    mne_fwd
    mne_io
    mne_mri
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

# Disabling one of these tools must not disable the original parity cases.
foreach(tool IN ITEMS
        mne_annot2labels mne_make_eeg_layout mne_make_source_space
        mne_make_sphere_bem mne_prepare_bem_model mne_setup_forward_model
        mne_setup_mri mne_flash_bem mne_watershed_bem)
    if(TARGET ${tool})
        add_dependencies(${PROJECT_NAME} ${tool})
    endif()
endforeach()
if(TARGET mne_flash_bem OR TARGET mne_watershed_bem)
    add_dependencies(${PROJECT_NAME} mne_freesurfer_stub)
    target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_FREESURFER_STUB="$<TARGET_FILE:mne_freesurfer_stub>")
endif()

target_compile_definitions(${PROJECT_NAME} PRIVATE DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 120
    REQUIRES_TARGETS ${TOOLS})
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
