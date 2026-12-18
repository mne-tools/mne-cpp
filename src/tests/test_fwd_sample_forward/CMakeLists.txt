# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Qt-free: the forward solution of the cookbook (ForwardSolver) on the subject sample - MEG and EEG of
# sample_audvis_raw.fif, the oct-6 source space, the three-layer BEM solution, mindist 5 mm - against
# mne.make_forward_solution (data/forward_oracle.json, generated with MNE-Python by data/make_forward_oracle.py)
cmake_minimum_required(VERSION 3.14)
project(test_fwd_sample_forward LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 1020
    REQUIRES_DATA
        MNE-sample-data/MEG/sample/sample_audvis_raw.fif
        MNE-sample-data/MEG/sample/sample_audvis_raw-trans.fif
        MNE-sample-data/subjects/sample/bem/sample-oct-6-src.fif
        MNE-sample-data/subjects/sample/bem/sample-5120-5120-5120-bem-sol.fif)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_fwd_sample_forward.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_fwd mne_io mne_core mne_base Eigen3::Eigen)
target_compile_definitions(${PROJECT_NAME} PRIVATE DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
