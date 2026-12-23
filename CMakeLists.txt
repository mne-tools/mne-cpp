# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2022-2026 MNE-CPP Authors
#   Gabriel Motta <gabrielbenmotta@gmail.com>
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.15)
project(mne_cpp_root LANGUAGES NONE)

enable_testing()

# The doc tools and their tests live outside src but include the same C++23 headers
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Root entry point for IDEs; keep the real project definition in src
# so existing paths that rely on PROJECT_SOURCE_DIR remain unchanged.
add_subdirectory(src)
add_subdirectory(doc)

if(BUILD_TESTS AND TARGET mne_doc_shots)
	add_subdirectory(src/tests/test_doc_shots)
endif()
