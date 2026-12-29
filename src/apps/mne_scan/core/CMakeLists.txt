# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# The Qt-free core of the new MNE Scan (D37): the session, presets, the event log and the client of the service; the
# session hosts the digitization of the Digitize step on the core of MNE Digitize (D59) and the rules for what agents
# record and stimulate (D67).
cmake_minimum_required(VERSION 3.14)
project(mne_scan_core LANGUAGES CXX)

set(SOURCES
    scan_agent_safety.cpp
    scan_alpha.cpp
    scan_alpha_replay.cpp
    scan_client.cpp
    scan_event_log.cpp
    scan_frame_correlation.cpp
    scan_frame_schedule.cpp
    scan_preset.cpp
    scan_result_summary.cpp
    scan_session.cpp
    scan_simulated_export.cpp
    scan_ubm_replay.cpp
    scan_ubm_stream.cpp
)

# As in Analyze, the shared SDK deliberately does not export the private probe.
if(BUILD_SHARED_LIBS)
    list(APPEND SOURCES ../../../libs/mne/ml/decoding/universal_brain_probe.cpp)
endif()

set(HEADERS
    scan_agent_safety.h
    scan_alpha.h
    scan_alpha_replay.h
    scan_client.h
    scan_event_log.h
    scan_exit_code.h
    scan_frame_correlation.h
    scan_frame_schedule.h
    scan_preset.h
    scan_result_summary.h
    scan_session.h
    scan_simulated_export.h
    scan_ubm_replay.h
    scan_ubm_stream.h
    scan_ubm_windows.h
)

add_library(${PROJECT_NAME} STATIC ${SOURCES} ${HEADERS})
target_include_directories(${PROJECT_NAME} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(${PROJECT_NAME} PUBLIC
    mne_digitize_core
    mne_engine
    mne_fs
    mne_acq
    mne_acq_fiff
    mne_mna
    mne_io
    mne_core
    mne_base
    Eigen3::Eigen)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_math mne_ml mne_dsp)
if(TARGET mne_ml_onnx)
    target_link_libraries(${PROJECT_NAME} PRIVATE mne_ml_onnx)
    target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_SCAN_HAS_ONNX)
endif()
set_target_properties(${PROJECT_NAME} PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PUBLIC STATICBUILD)
endif()
