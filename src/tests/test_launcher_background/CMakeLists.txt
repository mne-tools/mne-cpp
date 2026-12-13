# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Qt-free: MNE Launcher's background process (T28.4) - its schedule, downloads and installs, the gateway that follows
# the agent consent, its menu, one process at a time - and mne_launcher_gui --background without a tray icon, whose CPU
# time is measured while it waits and which stops cleanly; on a local catalog in folders of the test
cmake_minimum_required(VERSION 3.14)
project(test_launcher_background LANGUAGES CXX)

mne_add_test(${PROJECT_NAME}
    LABELS integration
    TIMEOUT 300
    REQUIRES_TARGETS mne_launcher_core)
if(MNE_TEST_SKIPPED)
    return()
endif()

add_executable(${PROJECT_NAME} test_launcher_background.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_launcher_core mne_network)
# The background process it runs
if(TARGET mne_launcher_gui)
    add_dependencies(${PROJECT_NAME} mne_launcher_gui)
endif()

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
