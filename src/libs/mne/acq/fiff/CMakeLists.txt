# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# mne_acq_fiff: the FIFF and BIDS bridge of mne_acq (Info conversion, FIFFRecorder, head digitization).
cmake_minimum_required(VERSION 3.14)
project(mne_acq_fiff
  LANGUAGES CXX
)

set(SOURCES
  head_digitization.cpp
  simulated_digitizer.cpp
  stream_info_conversion.cpp
  fiff_replay_backend.cpp
  fiff_recorder.cpp
  detail/direct_file.cpp
)

set(PRIVATE_HEADERS
  detail/direct_file.h
)

set(HEADERS
  acq_fiff.h
  acq_fiff_global.h
  head_digitization.h
  simulated_digitizer.h
  stream_info_conversion.h
  fiff_replay_backend.h
  fiff_recorder.h
)

add_library(${PROJECT_NAME} ${SOURCES} ${HEADERS} ${PRIVATE_HEADERS})

target_include_directories(${PROJECT_NAME} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../../..> $<INSTALL_INTERFACE:include>)

# Info appears in stream_info_conversion.h, so its clients need mne_io too, and Eigen, which the headers of Info use
# (mne_core and mne_io link it privately).
target_link_libraries(${PROJECT_NAME} PUBLIC mne_acq mne_io mne_base Eigen3::Eigen)

target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_ACQ_FIFF_LIBRARY)
# Physical values are raw * scale + offset exactly as decode() computes them: no FMA contraction.
if(MSVC)
    set_source_files_properties(fiff_recorder.cpp PROPERTIES COMPILE_OPTIONS "/fp:precise;/fp:contract-")
else()
    set_source_files_properties(fiff_recorder.cpp PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
endif()
set_target_properties(${PROJECT_NAME} PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)

if(NOT BUILD_SHARED_LIBS)
  target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

install(TARGETS ${PROJECT_NAME} ${MNE_CPP_EXPORT_SET}
    RUNTIME DESTINATION bin COMPONENT ${PROJECT_NAME}
    LIBRARY DESTINATION lib COMPONENT ${PROJECT_NAME}
    ARCHIVE DESTINATION lib COMPONENT ${PROJECT_NAME}_sdk
)

foreach(_header ${HEADERS})
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/${_header}"
        DESTINATION include/mne/acq/fiff
        COMPONENT ${PROJECT_NAME}_sdk
    )
endforeach()
