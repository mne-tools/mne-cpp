# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Qt-free: HeadDigitization and SimulatedDigitizer (T25.1) - the MNE sample subject digitized by a simulated stylus
# while the head moves, saved as -dig.fif and BIDS and compared with MNE-Python and MNE-BIDS, and every check on a
# constructed head. The tests that need the sample data skip without it.
cmake_minimum_required(VERSION 3.14)
project(test_acq_fiff_head_digitization LANGUAGES CXX)

add_executable(${PROJECT_NAME} test_acq_fiff_head_digitization.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_acq_fiff mne_io mne_core mne_base Eigen3::Eigen)
target_compile_definitions(${PROJECT_NAME} PRIVATE
    DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data"
    CHECK_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/check_digitization.py")
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

set_target_properties(${PROJECT_NAME} PROPERTIES WIN32_EXECUTABLE FALSE MACOSX_BUNDLE FALSE)

mne_add_test(${PROJECT_NAME}
    LABELS unit parity
    TIMEOUT 600)
