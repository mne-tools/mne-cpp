# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2022-2026 MNE-CPP Authors
#   Gabriel Motta <gabrielbenmotta@gmail.com>
#   Juan GPC <jgarciaprieto@mgh.harvard.edu>
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_mne_anonymize LANGUAGES CXX)

enable_testing()
# In a time zone with daylight saving time (Central Europe), so that shifting a date across a change of the clocks is
# tested: the dates written are UTC dates whatever the time zone
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 60
    ENVIRONMENT "TZ=CET-1CEST,M3.5.0,M10.5.0/3"
    REQUIRES_TARGETS mne_anonymize_core mne_anonymize
    REQUIRES_DATA
        mne-cpp-test-data/MEG/sample)
if(MNE_TEST_SKIPPED)
    return()
endif()

# The command line of mne_anonymize on the core of MNE Anonymize (src/apps/mne_anonymize/core)
set(SOURCES
    test_mne_anonymize.cpp
    ../../tools/preprocessing/mne_anonymize/settingscontrollercl.cpp
    ../../tools/preprocessing/mne_anonymize/settingscontrollercl.h
)

add_executable(${PROJECT_NAME} ${SOURCES})

if(WITH_CODE_COV)
  target_compile_options(${PROJECT_NAME} PRIVATE --coverage -O1 -g)
endif()

set(MNE_LIBS_REQUIRED
  mne_base
  mne_core
  mne_io
  mne_anonymize_core
)

target_link_libraries(${PROJECT_NAME} PRIVATE
  ${MNE_LIBS_REQUIRED}
  Eigen3::Eigen
)

# The tests run the mne_anonymize binary and read the fixtures of data/make_anonymize_oracle.py
add_dependencies(${PROJECT_NAME} mne_anonymize)
target_compile_definitions(${PROJECT_NAME} PRIVATE ANONYMIZE_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
