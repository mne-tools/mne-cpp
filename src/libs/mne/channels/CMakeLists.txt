# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(mne_channels
  LANGUAGES CXX
)

set(SOURCES
  asa_electrode_reader.cpp
  channel_derivation.cpp
  channel_selection_file.cpp
  dig_montage.cpp
  meg_canonical_info.cpp
  layout.cpp
  layout_maker.cpp
  ieeg/ieeg_implantation.cpp
  ieeg/bids_implantation.cpp
  ieeg/ieeg_surface_map.cpp
)

set(HEADERS
  channels.h
  channels_global.h
  asa_electrode_reader.h
  channel_derivation.h
  channel_selection.h
  channel_selection_file.h
  dig_montage.h
  meg_canonical_info.h
  layout.h
  layout_maker.h
  layout_port.h
  ieeg/ieeg_implantation.h
  ieeg/bids_implantation.h
  ieeg/ieeg_surface_map.h
)

add_library(${PROJECT_NAME} ${SOURCES} ${HEADERS})
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/MneWarnings.cmake)
mne_warn_on_narrowing(${PROJECT_NAME})

# MNE-Python's colin27_1005 and colin27_1020 electrode tables, behind make_standard_montage(), embedded as string
# literals
foreach(_table 1005 1020)
    set(_elc "${CMAKE_CURRENT_SOURCE_DIR}/data/colin27_${_table}.elc")
    file(READ "${_elc}" COLIN27_ELC)
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/colin27_${_table}_elc.inc" CONTENT "R\"elc(@COLIN27_ELC@)elc\"\n" @ONLY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_elc}")
endforeach()

# MNE-Python's canonical MEG sensor tables (mne/channels/data/canonical_meg), behind read_meg_canonical_info(),
# embedded as string literals in pieces of at most 12 kB (MSVC limits a single literal to 16 kB)
foreach(_system neuromag306 ctf151 ctf275)
    set(_csv "${CMAKE_CURRENT_SOURCE_DIR}/data/canonical_meg/${_system}.csv")
    file(STRINGS "${_csv}" _lines)
    set(CANONICAL_MEG_CSV "")
    set(_chunk "")
    foreach(_line IN LISTS _lines)
        string(LENGTH "${_chunk}" _length)
        if(_length GREATER 12000)
            string(APPEND CANONICAL_MEG_CSV "R\"csv(${_chunk})csv\"\n")
            set(_chunk "")
        endif()
        string(APPEND _chunk "${_line}\n")
    endforeach()
    string(APPEND CANONICAL_MEG_CSV "R\"csv(${_chunk})csv\"\n")
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/canonical_meg_${_system}.inc" CONTENT "@CANONICAL_MEG_CSV@" @ONLY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_csv}")
endforeach()

target_include_directories(${PROJECT_NAME} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..> $<INSTALL_INTERFACE:include>)
target_include_directories(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

target_link_libraries(${PROJECT_NAME}
  PUBLIC
    mne_base
    mne_core
    Eigen3::Eigen
  PRIVATE
    mne_math
    mne_io) # read_implantation_bids() reads the electrodes and coordinate system of io/bids

target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_CHANNELS_LIBRARY)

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
        DESTINATION include/mne/channels/${_dir}
        COMPONENT ${PROJECT_NAME}_sdk
    )
endforeach()
