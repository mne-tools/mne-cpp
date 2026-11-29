# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Stand-in for the FreeSurfer programs run by mne_watershed_bem and mne_flash_bem. The tests copy it into a fake
# $FREESURFER_HOME/bin under each program's name, so it is a plain C++ program without Qt or MNE-CPP libraries.
cmake_minimum_required(VERSION 3.14)
project(mne_freesurfer_stub LANGUAGES CXX)

add_executable(${PROJECT_NAME} freesurfer_stub.cpp)

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)
