# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(mne_mna
  LANGUAGES CXX
)

set(SOURCES
  mna_types.cpp
  project_file_ref.cpp
  recording.cpp
  session.cpp
  subject.cpp
  project.cpp
  mna_file.cpp
  pipeline_port.cpp
  pipeline_node.cpp
  parameter_binding.cpp
  parameter_tree.cpp
  pipeline_graph.cpp
  pipeline_script.cpp
  project_verification.cpp
  engine_setup.cpp
)

set(HEADERS
  mna.h
  mna_global.h
  mna_types.h
  detail/struct_codec.h
  project_file_ref.h
  recording.h
  session.h
  subject.h
  project.h
  mna_file.h
  pipeline_port.h
  pipeline_node.h
  parameter_binding.h
  parameter_tree.h
  pipeline_graph.h
  pipeline_script.h
  project_verification.h
  engine_setup.h
)

add_library(${PROJECT_NAME} ${SOURCES} ${HEADERS})

target_include_directories(${PROJECT_NAME} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..> $<INSTALL_INTERFACE:include>)

# The public headers use the base JSON, CBOR and error types
target_link_libraries(${PROJECT_NAME} PUBLIC mne_base)

target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_MNA_LIBRARY)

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
        DESTINATION include/mne/mna/${_dir}
        COMPONENT sdk
    )
endforeach()
