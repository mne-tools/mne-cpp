# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2022-2026 MNE-CPP Authors
#   Gabriel Motta <gabrielbenmotta@gmail.com>
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${BINARY_OUTPUT_DIRECTORY}/bin)
if(WIN32)
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})
endif()

if(APPLE)
  set(CMAKE_INSTALL_RPATH
    "@executable_path/../lib"            # flat binary:  bin/app        → bin/../lib
    "@executable_path/../../../../lib"   # .app bundle:  bin/X.app/Contents/MacOS/X → bin/../lib
  )
  if(NOT BUILD_MAC_APP_BUNDLE)
    set(CMAKE_MACOSX_RPATH TRUE)
  endif()
else()
  set(CMAKE_INSTALL_RPATH "\${ORIGIN}/../lib")
endif()
list(APPEND CMAKE_INSTALL_RPATH ${MNE_QT_RPATH})
set(CMAKE_BUILD_WITH_INSTALL_RPATH TRUE)
set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)

# ── Code-coverage instrumentation ───────────────────────────────────────
if(WITH_CODE_COV)
  add_compile_options("--coverage" "-O1" "-g")
  add_link_options("--coverage")
endif()

##==============================================================================
## Applications on the shared frame

option(BUILD_MNE_SCAN "Build MNE Scan" ON)
option(BUILD_MNE_ANALYZE "Build MNE Analyze" ON)
option(BUILD_MNE_INSPECT "Build MNE Inspect, the quick viewer on the core of MNE Analyze" ON)
option(BUILD_MNE_BROWSE "Build MNE Browse" ON)
option(BUILD_MNE_ANONYMIZE_GUI "Build the window of MNE Anonymize, mne_anonymize_gui" ON)
option(BUILD_MNE_DIGITIZE "Build MNE Digitize" ON)
option(BUILD_MNE_LAUNCHER_WINDOW "Build mne_launcher_gui, MNE Launcher's window and background process" ON)

# MNE Scan, MNE Analyze, MNE Inspect, MNE Browse and MNE Anonymize build without Qt
# The core and views of MNE Digitize serve MNE Scan's Digitize step too (D59); its application only with BUILD_MNE_DIGITIZE
if(NOT WASM AND (BUILD_MNE_DIGITIZE OR BUILD_MNE_SCAN))
  add_subdirectory(mne_digitize)
endif()
if(NOT WASM AND BUILD_MNE_SCAN)
  add_subdirectory(mne_scan)
endif()
# MNE Analyze runs in the browser as well, but for the FreeSurfer reconstruction (D51)
if(BUILD_MNE_ANALYZE)
  add_subdirectory(mne_analyze)
  # MNE Inspect is a profile of MNE Analyze's core and views (D62)
  if(NOT WASM AND BUILD_MNE_INSPECT)
    add_subdirectory(mne_inspect)
  endif()
endif()
# MNE Browse runs in the browser as well (D51)
if(BUILD_MNE_BROWSE)
  add_subdirectory(mne_browse)
endif()
# MNE Launcher's window and background process; Qt-free, with the SDL backend only (D63)
if(NOT WASM)
  add_subdirectory(mne_launcher)
endif()
# The core of MNE Anonymize is built always: the command-line tool mne_anonymize runs its commands
add_subdirectory(mne_anonymize)

# One access header per library each file uses (T11.4); multi-file targets precompile them
mne_precompile_consumer_headers(${CMAKE_CURRENT_SOURCE_DIR})
