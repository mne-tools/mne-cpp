# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(mne_math
  LANGUAGES CXX
)

set(SOURCES
  mne_math.cpp
  linalg.cpp
  numerics.cpp
  simplex_algorithm.cpp
  sphere.cpp
  warp.cpp
  kmeans.cpp
  multitaper.cpp
  mat_file.cpp
  matrix_io.cpp
  random_state.cpp
)

set(HEADERS
  math.h
  math_global.h
  mne_math.h
  matrix.h
  linalg.h
  numerics.h
  sphere.h
  warp.h
  simplex_algorithm.h
  matrix_io.h
  interop/eigen.h
  interop/eigen_io.h
  interop/span.h
  kmeans.h
  multitaper.h
  mat_file.h
  random_state.h
)

add_library(${PROJECT_NAME} ${SOURCES} ${HEADERS})
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/MneWarnings.cmake)
mne_warn_on_narrowing(${PROJECT_NAME})

target_include_directories(${PROJECT_NAME} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..> $<INSTALL_INTERFACE:include>)

target_link_libraries(${PROJECT_NAME} PUBLIC
  mne_base
  PRIVATE
  Eigen3::Eigen)

target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_MATH_LIBRARY)

option(MNE_USE_LAPACK "Use an LP64 system LAPACK for the offline math decompositions" OFF)
if(MNE_USE_LAPACK)
    if(DEFINED BLA_SIZEOF_INTEGER AND NOT BLA_SIZEOF_INTEGER STREQUAL "4")
        message(FATAL_ERROR "MNE_USE_LAPACK requires LP64 (BLA_SIZEOF_INTEGER=4)")
    endif()
    set(BLA_SIZEOF_INTEGER 4)
    find_package(LAPACK REQUIRED)
    target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_USE_LAPACK)
    if(TARGET LAPACK::LAPACK)
        target_link_libraries(${PROJECT_NAME} PRIVATE LAPACK::LAPACK)
    else()
        target_link_libraries(${PROJECT_NAME} PRIVATE ${LAPACK_LIBRARIES})
    endif()
endif()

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
        DESTINATION include/mne/math/${_dir}
        COMPONENT ${PROJECT_NAME}_sdk
    )
endforeach()
