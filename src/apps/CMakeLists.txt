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
## GUI applications. mne_dipole_fit also supports headless CLI operation.

option(BUILD_MNE_SCAN "Build MNE Scan" ON)
option(BUILD_MNE_ANALYZE "Build MNE Analyze" ON)
option(BUILD_MNE_ANALYZE_STUDIO "Build MNE Analyze Studio" ON)
option(BUILD_MNE_DIPOLE_FIT "Build MNE Dipole Fit" ON)
option(BUILD_MNE_BROWSE "Build MNE Browse" ON)
option(BUILD_MNE_INSPECT "Build MNE Inspect" ON)
option(BUILD_MNE_ALIGN "Build MNE Align" ON)
option(BUILD_MNE_ANONYMIZE_GUI "Build the GUI of MNE Anonymize" ON)

# MNE Scan 3.0 builds without Qt (its 2.x predecessor mne_scan2 only with Qt); every other application needs Qt
if(NOT WASM AND BUILD_MNE_SCAN)
  add_subdirectory(mne_scan)
endif()

if(MNE_BUILD_QT)
  if(BUILD_MNE_ANALYZE)
    add_subdirectory(mne_analyze)
  endif()
  if(BUILD_MNE_ANALYZE_STUDIO)
    add_subdirectory(mne_analyze_studio)
  endif()
  if(BUILD_MNE_INSPECT AND TARGET mne_viz_qt)
    add_subdirectory(mne_inspect)
  endif()
  if(BUILD_MNE_BROWSE)
    add_subdirectory(mne_browse)
  endif()
  if(NOT WASM)
    if(BUILD_MNE_DIPOLE_FIT)
      add_subdirectory(mne_dipole_fit)
    endif()
    if(BUILD_MNE_ALIGN AND TARGET mne_viz_qt)
      add_subdirectory(mne_align)
    endif()
    if(BUILD_MNE_ANONYMIZE_GUI)
      add_subdirectory(mne_anonymize_gui)
    endif()
  endif()
endif()

# One access header per library each file uses (T11.4); multi-file targets precompile them
mne_precompile_consumer_headers(${CMAKE_CURRENT_SOURCE_DIR})
