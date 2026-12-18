# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Qt-free: the anatomy step of the cookbook (source spaces, BEM model and solution, head surface) on the subject
# sample against MNE-Python
cmake_minimum_required(VERSION 3.14)
project(test_fwd_anatomy_setup LANGUAGES CXX)

enable_testing()
mne_add_test(${PROJECT_NAME}
    LABELS integration parity
    TIMEOUT 1440
    REQUIRES_DATA
        MNE-sample-data/subjects/sample/surf/lh.white
        MNE-sample-data/subjects/sample/surf/lh.sphere
        MNE-sample-data/subjects/sample/surf/rh.sphere
        MNE-sample-data/subjects/sample/surf/lh.seghead
        MNE-sample-data/subjects/sample/bem/inner_skull.surf
        MNE-sample-data/subjects/sample/bem/outer_skull.surf
        MNE-sample-data/subjects/sample/bem/outer_skin.surf)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_fwd_anatomy_setup.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_fwd mne_base Eigen3::Eigen)
target_compile_definitions(${PROJECT_NAME} PRIVATE DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
