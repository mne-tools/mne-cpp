# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2022-2026 MNE-CPP Authors
#   Gabriel Motta <gabrielbenmotta@gmail.com>
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(mne_connectivity LANGUAGES CXX)

set(SOURCES
    metrics/amplitude_envelope_correlation.cpp
    metrics/connectivity_metric.cpp
    metrics/correlation.cpp
    metrics/cross_correlation.cpp
    metrics/coherency.cpp
    metrics/coherence.cpp
    metrics/imag_coherence.cpp
    metrics/unbiased_squared_phase_lag_index.cpp
    metrics/phase_locking_value.cpp
    metrics/weighted_phase_lag_index.cpp
    metrics/debiased_squared_weighted_phase_lag_index.cpp
    metrics/phase_lag_index.cpp
    metrics/mvar_model.cpp
    metrics/granger_causality.cpp
    metrics/directed_transfer_function.cpp
    metrics/partial_directed_coherence.cpp
    network/connectivity_network.cpp
    network/network_edge.cpp
    connectivity_data.cpp
    compute_connectivity.cpp
)

set(HEADERS
    connectivity_global.h
    metrics/amplitude_envelope_correlation.h
    metrics/connectivity_metric.h
    metrics/correlation.h
    metrics/cross_correlation.h
    metrics/coherency.h
    metrics/coherence.h
    metrics/imag_coherence.h
    metrics/unbiased_squared_phase_lag_index.h
    metrics/phase_locking_value.h
    metrics/weighted_phase_lag_index.h
    metrics/debiased_squared_weighted_phase_lag_index.h
    metrics/phase_lag_index.h
    metrics/mvar_model.h
    metrics/granger_causality.h
    metrics/directed_transfer_function.h
    metrics/partial_directed_coherence.h
    network/connectivity_network.h
    network/network_node.h
    network/network_edge.h
    connectivity_data.h
    connectivity.h
    compute_connectivity.h
)

add_library(${PROJECT_NAME} ${SOURCES} ${HEADERS})

target_include_directories(${PROJECT_NAME} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..> $<INSTALL_INTERFACE:include>)

set(MNE_LIBS_REQUIRED 
    mne_base
    mne_math
    mne_io
    mne_fs
    mne_fwd
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    ${MNE_LIBS_REQUIRED}
    Eigen3::Eigen)

target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_CONNECTIVITY_LIBRARY)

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
        DESTINATION include/mne/connectivity/${_dir}
        COMPONENT sdk
    )
endforeach()

