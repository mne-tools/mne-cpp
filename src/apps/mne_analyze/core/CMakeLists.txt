# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# The Qt-free core of MNE Analyze (D55): the session document with its subject, files, estimate and view state, the
# File contents tile's reports, MNA projects and the analyze.* commands on the shared application frame of mne_viz.
cmake_minimum_required(VERSION 3.14)
project(mne_analyze_core LANGUAGES CXX)

set(SOURCES
    analyze_anatomy.cpp
    analyze_command_line.cpp
    analyze_commands.cpp
    analyze_connectivity.cpp
    analyze_coreg.cpp
    analyze_decoding.cpp
    analyze_dipoles.cpp
    analyze_file_content.cpp
    analyze_file_kind.cpp
    analyze_inverse.cpp
    analyze_mri_planes.cpp
    analyze_preprocess.cpp
    analyze_project.cpp
    analyze_recompute.cpp
    analyze_results.cpp
    analyze_schema.cpp
    analyze_scripts.cpp
    analyze_batch.cpp
    analyze_session.cpp
    analyze_ubm_probe.cpp
)

# The shared SDK deliberately does not export the private probe.
if(BUILD_SHARED_LIBS)
    list(APPEND SOURCES ../../../libs/mne/ml/decoding/universal_brain_probe.cpp)
endif()

set(HEADERS
    analyze_anatomy.h
    analyze_command_line.h
    analyze_commands.h
    analyze_connectivity.h
    analyze_coreg.h
    analyze_dipoles.h
    analyze_file_content.h
    analyze_file_kind.h
    analyze_inverse.h
    analyze_mri_planes.h
    analyze_project.h
    analyze_results.h
    analyze_schema.h
    analyze_session.h
    analyze_ubm_probe.h
)

add_library(${PROJECT_NAME} STATIC ${SOURCES} ${HEADERS})
target_include_directories(${PROJECT_NAME} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# The application icon, compiled in: the brand mark of the window needs no resource file
mne_embed_resource(${PROJECT_NAME} FILE ${CMAKE_CURRENT_SOURCE_DIR}/../app/resources/images/appIcons/icon_mne-analyze_256x256.png
                   FUNCTION mne::analyze_icon_png)
target_link_libraries(${PROJECT_NAME} PUBLIC
    mne_viz
    mne_connectivity
    mne_engine
    mne_mna
    mne_inv
    mne_dsp
    mne_stats
    mne_fwd
    mne_fs
    mne_mri
    mne_channels
    mne_io
    mne_core
    mne_base
    Eigen3::Eigen)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_math mne_ml)
if(TARGET mne_ml_onnx)
    target_link_libraries(${PROJECT_NAME} PRIVATE mne_ml_onnx)
    target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_ANALYZE_HAS_ONNX)
endif()
set_target_properties(${PROJECT_NAME} PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PUBLIC STATICBUILD)
endif()
