# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(mne_core LANGUAGES CXX)

set(SOURCES
    channel_name.cpp
    channel_position.cpp
    channel_info.cpp
    named_matrix.cpp
    position_set.cpp
    transform.cpp
    transform_set.cpp
    dig_point.cpp
    dig_point_set.cpp
    digitizer_data.cpp
    compensation.cpp
    projection.cpp
    info_base.cpp
    info.cpp
    annotations.cpp
    annotation_event_utils.cpp
    hed_schema.cpp
    hed_string.cpp
    hed_annotations.cpp
    evoked.cpp
    epochs.cpp
    raw.cpp
    events.cpp
    evoked_set.cpp
    covariance.cpp
)

set(HEADERS
    core.h
    core_global.h
    constants.h
    channel_name.h
    channel_position.h
    channel_info.h
    named_matrix.h
    position_set.h
    transform.h
    transform_set.h
    dig_point.h
    dig_point_set.h
    digitizer_data.h
    compensation.h
    projection.h
    info_id.h
    info_base.h
    info.h
    annotations.h
    annotation_event_utils.h
    hed_schema.h
    hed_string.h
    hed_annotations.h
    evoked.h
    epochs.h
    raw.h
    average_description.h
    events.h
    evoked_set.h
    covariance.h
    covariance_description.h
)

add_library(${PROJECT_NAME} ${SOURCES} ${HEADERS})

target_include_directories(${PROJECT_NAME} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..> $<INSTALL_INTERFACE:include>)

set(MNE_LIBS_REQUIRED
    mne_base
    mne_math
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    ${MNE_LIBS_REQUIRED}
    Eigen3::Eigen)

# The public headers return std::expected.
target_compile_features(${PROJECT_NAME} PUBLIC cxx_std_23)

target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_CORE_LIBRARY)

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
        DESTINATION include/mne/core/${_dir}
        COMPONENT ${PROJECT_NAME}_sdk
    )
endforeach()
