# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(mne_stats LANGUAGES CXX)

set(SOURCES
    t_test.cpp
    f_test.cpp
    multiple_comparison_correction.cpp
    adjacency.cpp
    cluster_permutation_test.cpp
    covariance_estimator.cpp
    covariance_estimation.cpp
    erp_measures.cpp
)

set(HEADERS
    stats.h
    stats_global.h
    stats_types.h
    t_test.h
    f_test.h
    multiple_comparison_correction.h
    adjacency.h
    cluster_permutation_test.h
    covariance_estimator.h
    covariance_estimation.h
    erp_measures.h
)

add_library(${PROJECT_NAME} ${SOURCES} ${HEADERS})
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/MneWarnings.cmake)
mne_warn_on_narrowing(${PROJECT_NAME})

target_include_directories(${PROJECT_NAME} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..> $<INSTALL_INTERFACE:include>)

set(MNE_LIBS_REQUIRED 
    mne_base
    mne_math
    mne_io
)

# The covariance estimators take and give the data model of mne_core.
target_link_libraries(${PROJECT_NAME} PUBLIC mne_core)
target_link_libraries(${PROJECT_NAME} PRIVATE
    ${MNE_LIBS_REQUIRED}
    Eigen3::Eigen)

target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_STATS_LIBRARY)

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
        DESTINATION include/mne/stats/${_dir}
        COMPONENT ${PROJECT_NAME}_sdk
    )
endforeach()
