# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# The minimal acquisition program (G15, T13.7): standard C++ only, the backends it uses registered explicitly. CI
# builds it statically and tracks its size (scripts/quality/check_static_size.py).
cmake_minimum_required(VERSION 3.14)
project(test_acq_minimal_program LANGUAGES CXX)

add_executable(${PROJECT_NAME} test_acq_minimal_program.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_acq mne_acq_fiff)

set_target_properties(${PROJECT_NAME} PROPERTIES WIN32_EXECUTABLE FALSE MACOSX_BUNDLE FALSE)

mne_add_test(${PROJECT_NAME}
    LABELS integration
    TIMEOUT 120)
