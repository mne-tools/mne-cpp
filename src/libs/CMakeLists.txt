# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2022-2026 MNE-CPP Authors
#   Gabriel Motta <gabrielbenmotta@gmail.com>
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${BINARY_OUTPUT_DIRECTORY}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${BINARY_OUTPUT_DIRECTORY}/lib)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${BINARY_OUTPUT_DIRECTORY}/lib)

if(WIN32)
  set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${BINARY_OUTPUT_DIRECTORY}/bin)
  set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${BINARY_OUTPUT_DIRECTORY}/bin)
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${BINARY_OUTPUT_DIRECTORY}/bin)
  set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_RELEASE ${CMAKE_LIBRARY_OUTPUT_DIRECTORY})
  set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_DEBUG   ${CMAKE_LIBRARY_OUTPUT_DIRECTORY})
  set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY_RELEASE ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY})
  set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY_DEBUG   ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY})
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG   ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})

  message(STATUS CMAKE_LIBRARY_OUTPUT_DIRECTORY_RELEASE
    =${CMAKE_LIBRARY_OUTPUT_DIRECTORY_RELEASE})
  message(STATUS CMAKE_LIBRARY_OUTPUT_DIRECTORY_DEBUG
    =${CMAKE_LIBRARY_OUTPUT_DIRECTORY_DEBUG})
  message(STATUS CMAKE_ARCHIVE_OUTPUT_DIRECTORY_RELEASE
    =${CMAKE_ARCHIVE_OUTPUT_DIRECTORY_RELEASE})
  message(STATUS CMAKE_ARCHIVE_OUTPUT_DIRECTORY_DEBUG
    =${CMAKE_ARCHIVE_OUTPUT_DIRECTORY_DEBUG})
  message(STATUS CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE
    =${CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE})
  message(STATUS CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG
    =${CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG})
endif()

message(STATUS CMAKE_LIBRARY_OUTPUT_DIRECTORY=${CMAKE_LIBRARY_OUTPUT_DIRECTORY})
message(STATUS CMAKE_ARCHIVE_OUTPUT_DIRECTORY=${CMAKE_ARCHIVE_OUTPUT_DIRECTORY})
message(STATUS CMAKE_RUNTIME_OUTPUT_DIRECTORY=${CMAKE_RUNTIME_OUTPUT_DIRECTORY})

if(APPLE)
  set(CMAKE_INSTALL_RPATH "@executable_path/../lib")
  if(NOT BUILD_MAC_APP_BUNDLE)
    set(CMAKE_MACOSX_RPATH TRUE)
  endif()
else()
  set(CMAKE_INSTALL_RPATH "\${ORIGIN}/")
endif()

# One export set and two install components per library (cmake/MneLibraryExport.cmake)
set(CMAKE_PROJECT_INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/MneLibraryExport.cmake")

set(CMAKE_BUILD_WITH_INSTALL_RPATH TRUE)
set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)

# ── Code-coverage instrumentation ──────────────────────────────────────
# When WITH_CODE_COV is ON the --coverage flag is applied here so that
# library code produces .gcno/.gcda files.  The same flag is also applied
# in src/apps/ and src/tools/ CMakeLists.txt.
if(WITH_CODE_COV)
  add_compile_options("--coverage" "-O1" "-g")
  add_link_options("--coverage")
endif()

add_subdirectory(mne/base)
add_subdirectory(mne/math)

# Optional interop belongs to the SDK, not to the core math include surface.
install(FILES mne/interop/eigen.h mne/interop/eigen_io.h mne/interop/span.h DESTINATION include/mne/interop COMPONENT mne_math_sdk)
add_subdirectory(mne/channels)
if(NOT WASM) # WebAssembly cannot start processes
  add_subdirectory(mne/pybridge)
endif()

add_subdirectory(mne/core)
add_subdirectory(mne/io)
add_subdirectory(mne/viz)
if(BUILD_VIZ_SDL) # the SDL3 backend of mne_viz; needs SDL3
  add_subdirectory(mne/viz/backends/sdl)
endif()
add_subdirectory(mne/fs)
add_subdirectory(mne/mri)

add_subdirectory(mne/fwd)
add_subdirectory(mne/inv)
add_subdirectory(mne/network)
add_subdirectory(mne/connectivity)
add_subdirectory(mne/dsp)
add_subdirectory(mne/acq)
add_subdirectory(mne/acq/fiff)

add_subdirectory(mne/mna)
add_subdirectory(mne/ml)
add_subdirectory(mne/ml/backends/onnx) # the ONNX Runtime backend of mne_ml; needs ONNX Runtime
add_subdirectory(mne/stats)
add_subdirectory(mne/engine)

include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/MneQtFree.cmake)
mne_require_qt_free(${CMAKE_CURRENT_SOURCE_DIR})

# mne_viz_qt is the Qt backend of mne_viz and the only library that may use Qt.
if(MNE_BUILD_QT)
  list(APPEND CMAKE_INSTALL_RPATH ${MNE_QT_RPATH})
  add_subdirectory(mne/viz/backends/qt)
endif()

# Every library is MNE-CPP::<name>, without the mne_ prefix of its target, in the SDK (EXPORT_NAME) and in the
# build tree (ALIAS): mne_inv is MNE-CPP::inv, like Qt6::Network.
get_property(_mne_lib_dirs DIRECTORY PROPERTY SUBDIRECTORIES)
foreach(_dir IN LISTS _mne_lib_dirs)
  get_property(_targets DIRECTORY "${_dir}" PROPERTY BUILDSYSTEM_TARGETS)
  foreach(_target IN LISTS _targets)
    get_target_property(_type ${_target} TYPE)
    if(NOT _type MATCHES "^(STATIC|SHARED|MODULE)_LIBRARY$")
      continue()
    endif()
    if(_target MATCHES "^mne_(.+)$")
      set_target_properties(${_target} PROPERTIES EXPORT_NAME ${CMAKE_MATCH_1})
      add_library(MNE-CPP::${CMAKE_MATCH_1} ALIAS ${_target})
    endif()
  endforeach()
endforeach()
unset(_mne_lib_dirs)

include(${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/MnePrecompiledHeaders.cmake)
mne_precompile_headers(${CMAKE_CURRENT_SOURCE_DIR})

include(${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/MneHeaderCheck.cmake)
mne_add_header_check(${CMAKE_CURRENT_SOURCE_DIR})
