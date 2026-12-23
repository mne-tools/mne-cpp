# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# mne_acq: acquisition and stimulation (streams, clocks, the device sources in devices/ with their simulators,
# the serial port and the Polhemus coregistration) and the Lab Streaming Layer in lsl/ (outlets, inlets, discovery
# and the lsl:// source). It depends on mne_base and mne_network only (no Qt; Eigen privately), so this file also
# works as a top-level project for embedded and cross builds:
# cmake -S src/libs/mne/acq -B build-acq
cmake_minimum_required(VERSION 3.21)
project(mne_acq
  LANGUAGES CXX
)

if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_CXX_STANDARD 23)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    find_package(Eigen3 REQUIRED NO_MODULE)
    add_subdirectory(../base base)
    add_subdirectory(../network network)
endif()

set(SOURCES
  acq_global.cpp
  stream_error.cpp
  thread_policy.cpp
  stream_timebase.cpp
  sample_stream.cpp
  stream_reader.cpp
  sample_convert.cpp
  detail/ring_memory.cpp
  detail/shared_library.cpp
  device_uri.cpp
  mr_readout.cpp
  device_backend.cpp
  output_capture.cpp
  acquisition_device.cpp
  device_registry.cpp
  backends/simulated_audio_backend.cpp
  backends/synthetic_backend.cpp
  devices/device_schemes.cpp
  devices/serial_port.cpp
  devices/brainamp/brainamp_backend.cpp
  devices/brainamp/brainamp_simulator.cpp
  devices/tmsi/tmsi_backend.cpp
  devices/tmsi/tmsi_simulator.cpp
  devices/gusbamp/gusbamp_backend.cpp
  devices/gusbamp/gusbamp_simulator.cpp
  devices/eego/eego_backend.cpp
  devices/eego/eego_simulator.cpp
  devices/eego/eego_driver.cpp
  devices/neuromag/neuromag_backend.cpp
  devices/neuromag/neuromag_fiff.cpp
  devices/neuromag/neuromag_simulator.cpp
  devices/polhemus/fastrak_record.cpp
  devices/polhemus/polhemus_backend.cpp
  devices/polhemus/polhemus_simulator.cpp
  devices/polhemus/polhemus_coregistration.cpp
  devices/polhemus/polhemus_digitizer.cpp
  devices/ftbuffer/ftbuffer_backend.cpp
  devices/ftbuffer/ftbuffer_client.cpp
  devices/ftbuffer/ftbuffer_simulator.cpp
  devices/babymeg/babymeg_backend.cpp
  devices/babymeg/babymeg_client.cpp
  devices/babymeg/babymeg_info.cpp
  devices/babymeg/babymeg_simulator.cpp
  devices/natus/natus_backend.cpp
  devices/natus/natus_simulator.cpp
  devices/rtserver/rtserver_backend.cpp
  devices/rtserver/rtserver_client.cpp
  devices/rtserver/rtserver_simulator.cpp
  devices/brainflow/brainflow_backend.cpp
  devices/brainflow/brainflow_library.cpp
  devices/brainflow/brainflow_stream.cpp
  devices/brainflow/brainflow_streamer.cpp
  devices/brainflow/streaming_board_backend.cpp
  devices/brainflow/brainflow_file_backend.cpp
  devices/blochsim/gradient_solver.cpp
  devices/blochsim/flash_sequence.cpp
  devices/blochsim/bloch_simulator.cpp
  devices/blochsim/blochsim_backend.cpp
  lsl/lsl_stream_info.cpp
  lsl/lsl_stream_inlet.cpp
  lsl/lsl_stream_outlet.cpp
  lsl/lsl_stream_discovery.cpp
  lsl/lsl_backend.cpp
  lsl/detail/lsl_protocol.cpp
)

set(PRIVATE_HEADERS
  detail/diagnostics.h
  detail/sample_stream_core.h
  detail/ring_memory.h
  detail/device_backend_impl.h
  detail/control_queue.h
  detail/device_uri_params.h
  detail/synthetic_backend.h
  detail/shared_library.h
  detail/fiff_codes.h
  devices/trigger_word.h
  devices/transport_error.h
  devices/brainamp/brainamp_transport.h
  devices/brainamp/brainamp_driver_p.h
  devices/tmsi/tmsi_transport.h
  devices/tmsi/tmsi_driver_p.h
  devices/gusbamp/gusbamp_transport.h
  devices/gusbamp/gusbamp_driver_p.h
  devices/eego/eego_transport.h
  devices/neuromag/neuromag_fiff.h
  devices/neuromag/neuromag_transport.h
  devices/polhemus/fastrak_record.h
  devices/polhemus/polhemus_transport.h
  devices/ftbuffer/ftbuffer_transport.h
  devices/babymeg/babymeg_transport.h
  devices/natus/natus_transport.h
  devices/rtserver/rtserver_transport.h
  devices/brainflow/brainflow_library.h
  devices/brainflow/brainflow_stream.h
  devices/brainflow/brainflow_boards.inc
  devices/blochsim/mr_units.h
  devices/blochsim/signal_graph.h
  devices/blochsim/gradient_solver.h
  devices/blochsim/flash_sequence.h
  devices/blochsim/bloch_simulator.h
  lsl/detail/lsl_protocol.h
)

set(HEADERS
  acq.h
  acq_global.h
  stream_error.h
  ring_memory_location.h
  sample_format.h
  clock_model.h
  thread_policy.h
  stream_timebase.h
  stream_info.h
  sample_block.h
  sample_convert.h
  stream_reader.h
  sample_stream.h
  device_backend.h
  device_control.h
  output_capture.h
  acquisition_device.h
  device_registry.h
  dlpack_export.h
  mr_readout.h
  devices/device_schemes.h
  devices/serial_port.h
  devices/brainflow/brainflow_streamer.h
  devices/polhemus/digitized_point_set.h
  devices/polhemus/polhemus_coregistration.h
  devices/polhemus/polhemus_digitizer.h
  lsl/lsl_stream_info.h
  lsl/lsl_stream_inlet.h
  lsl/lsl_stream_outlet.h
  lsl/lsl_stream_discovery.h
  lsl/lsl_backend.h
)

# Brain Products' BrainAmpIoCtl.h is not redistributable
set(MNE_BRAINAMP_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/devices/brainamp" CACHE PATH
    "Directory with BrainAmpIoCtl.h; the BrainAmp driver interface is built on Windows when it is there")
set(_brainamp_hardware OFF)
if(WIN32 AND EXISTS "${MNE_BRAINAMP_SDK_DIR}/BrainAmpIoCtl.h")
  set(_brainamp_hardware ON)
  list(APPEND SOURCES devices/brainamp/brainamp_driver_win32.cpp)
endif()

# The TMSi SDK and the g.USBamp API are system DLLs, loaded at run time
if(WIN32)
  list(APPEND SOURCES devices/tmsi/tmsi_driver_win32.cpp devices/gusbamp/gusbamp_driver_win32.cpp)
endif()

# The Neuromag acquisition runs on Linux; its client uses POSIX sockets and shared memory
if(UNIX AND NOT EMSCRIPTEN)
  list(APPEND SOURCES devices/neuromag/neuromag_dacq_posix.cpp)
endif()

set(FILE_TO_UPDATE acq_global.cpp)

set(SOURCE_PATHS ${SOURCES})
list(TRANSFORM SOURCE_PATHS PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")
set_source_files_properties(${FILE_TO_UPDATE} PROPERTIES OBJECT_DEPENDS "${SOURCE_PATHS}")

add_library(${PROJECT_NAME} ${SOURCES} ${HEADERS} ${PRIVATE_HEADERS})

find_package(Threads REQUIRED)
target_link_libraries(${PROJECT_NAME} PUBLIC Threads::Threads mne_base)
# The device sources and LSL talk TCP and UDP through mne_network; the Polhemus coregistration computes with Eigen
target_link_libraries(${PROJECT_NAME} PRIVATE mne_network $<BUILD_INTERFACE:Eigen3::Eigen>)
target_link_libraries(${PROJECT_NAME} PRIVATE ${CMAKE_DL_LIBS}) # runtime-loaded device libraries
if(WIN32)
    target_link_libraries(${PROJECT_NAME} PRIVATE avrt) # MMCSS for realtime threads
endif()
if(MSVC AND WITH_WIN_DRIVER_COV)
    set_property(SOURCE devices/tmsi/tmsi_driver_win32.cpp devices/gusbamp/gusbamp_driver_win32.cpp APPEND PROPERTY COMPILE_OPTIONS /Z7)
    target_link_options(${PROJECT_NAME} PRIVATE /PROFILE /DEBUG:FULL)
endif()

target_include_directories(${PROJECT_NAME} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..> $<INSTALL_INTERFACE:include>)

# devices/serial_port.h uses std::expected
target_compile_features(${PROJECT_NAME} PUBLIC cxx_std_23)
# Export only ACQSHARED_EXPORT symbols everywhere, as Windows DLLs do, so a missing export fails on every OS.
set_target_properties(${PROJECT_NAME} PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)

target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_ACQ_LIBRARY)
if(_brainamp_hardware)
    target_include_directories(${PROJECT_NAME} PRIVATE "${MNE_BRAINAMP_SDK_DIR}")
    target_compile_definitions(${PROJECT_NAME} PUBLIC MNE_ACQ_BRAINAMP_HARDWARE)
endif()
# The converters define their arithmetic (multiply, then add): no FMA contraction on any target.
if(MSVC)
    set_source_files_properties(sample_convert.cpp PROPERTIES COMPILE_OPTIONS "/fp:precise;/fp:contract-")
else()
    set_source_files_properties(sample_convert.cpp PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
endif()
# Only the file that reports the commit sees its hash, so every other compile command stays the same across commits
if(DEFINED MNE_GIT_HASH_SHORT)
    set_property(SOURCE acq_global.cpp APPEND PROPERTY COMPILE_DEFINITIONS MNE_GIT_HASH_SHORT="${MNE_GIT_HASH_SHORT}" MNE_GIT_HASH_LONG="${MNE_GIT_HASH_LONG}")
endif()

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PUBLIC STATICBUILD)
endif()

install(TARGETS ${PROJECT_NAME} ${MNE_CPP_EXPORT_SET}
    RUNTIME DESTINATION bin COMPONENT ${PROJECT_NAME}
    LIBRARY DESTINATION lib COMPONENT ${PROJECT_NAME}
    ARCHIVE DESTINATION lib COMPONENT ${PROJECT_NAME}_sdk
)

foreach(_header ${HEADERS})
    get_filename_component(_dir "${_header}" DIRECTORY)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/${_header}"
        DESTINATION include/mne/acq/${_dir}
        COMPONENT ${PROJECT_NAME}_sdk
    )
endforeach()
