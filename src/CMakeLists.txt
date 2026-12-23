# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2022-2026 MNE-CPP Authors
#   Gabriel Motta <gabrielbenmotta@gmail.com>
#   Juan GPC <jgarciaprieto@mgh.harvard.edu>
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.15)
# Without it binaries require the build machine's macOS; 26.0 is the first whose libc++ has floating-point std::from_chars
set(CMAKE_OSX_DEPLOYMENT_TARGET "26.0" CACHE STRING "Minimum macOS version")
project(mne_cpp LANGUAGES CXX)

set(MNE_CPP_VERSION_MAJOR 3)
set(MNE_CPP_VERSION_MINOR 0)
set(MNE_CPP_VERSION_PATCH 0)
set(MNE_CPP_VERSION "${MNE_CPP_VERSION_MAJOR}.${MNE_CPP_VERSION_MINOR}.${MNE_CPP_VERSION_PATCH}")

# Make the project version available as a compile definition for CLI tools
add_compile_definitions(MNE_CPP_VERSION="${MNE_CPP_VERSION}")


##==============================================================================
## Global build options

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if((CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 16.1) OR
   (CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 18) OR
   (CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 16) OR
   (CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND MSVC_VERSION LESS 1939))
    message(FATAL_ERROR "MNE-CPP 3.0 requires GCC 16.1+, Clang 18+, Apple Clang 16+ or MSVC 19.39+ and native C++23 <mdspan>.")
endif()

include(CheckCXXSourceCompiles)
check_cxx_source_compiles([=[
    #include <mdspan>
    #include <cstddef>
    int main() {
        double data[6]{};
        std::mdspan<double, std::dextents<std::size_t, 2>, std::layout_left> a(data, 2, 3);
        a[1, 2] = 1.;
        return data[5] == 1. ? 0 : 1;
    }
]=] MNE_HAS_STD_MDSPAN)
if(NOT MNE_HAS_STD_MDSPAN)
    message(FATAL_ERROR "MNE-CPP requires native C++23 <mdspan> with multidimensional subscripting. For libstdc++, use GCC 16.1 or newer.")
endif()

option(BUILD_SHARED_LIBS "Build using shared libraries" ON)
if(APPLE)
    option(BUILD_MAC_APP_BUNDLE "Build app bundle on macos" ON)
else()
    option(BUILD_MAC_APP_BUNDLE "Build app bundle on macos" OFF)
endif()

option(BUILD_EXAMPLES "Build examples" ON)
option(BUILD_VIZ_SDL "Build mne_viz_sdl, the SDL3 backend of mne_viz, and its example ex_viz_sdl; needs SDL3" OFF)
option(BUILD_APPLICATIONS "Build applications" ON)
option(BUILD_TOOLS "Build CLI tools (when BUILD_APPLICATIONS is ON), with or without Qt" ON)
option(BUILD_TESTS "Build tests" OFF)

option(BUILD_ALL "Build entire project" OFF)

option(WITH_CODE_COV "Build with code coverage enabled" OFF)
option(WITH_SDL_CODE_COV "Instrument SDL coverage (Linux gcov or macOS LLVM source coverage)" OFF)
option(WITH_WIN_DRIVER_COV "Emit native coverage symbols for Windows acquisition bindings" OFF)

option(NO_IPC "Build project with no interprocess communication features (shared memory)" OFF)

option(WASM "Setup build for wasm" OFF)

option(USE_ONNXRUNTIME "Build mne_ml_onnx, the ONNX Runtime backend of the ml library" ON)

# Keep the build warning-free. Enabling this treats compiler warnings on
# MNE-CPP's own sources as errors so regressions cannot land. Third-party/
# external and generated (moc/uic/rcc) translation units are not affected here
# (they are compiled through their own targets/flags).
option(MNE_WARNINGS_AS_ERRORS "Treat compiler warnings as errors on MNE-CPP sources" OFF)

set(MNE_LOG_LEVEL "INFO" CACHE STRING "Default minimum log level: DEBUG, INFO, WARN, CRIT")
set_property(CACHE MNE_LOG_LEVEL PROPERTY STRINGS DEBUG INFO WARN CRIT)

set(MNE_LOG_MODE "PLAIN" CACHE STRING "Log output mode: PLAIN (raw text), FORMATTED (colored level prefixes)")
set_property(CACHE MNE_LOG_MODE PROPERTY STRINGS PLAIN FORMATTED)

##==============================================================================
## Set up compilation based on options

if(BUILD_ALL)
  set(BUILD_EXAMPLES ON)
  set(BUILD_TESTS ON)
  set(BUILD_APPLICATIONS ON)
  set(BUILD_TOOLS ON)
endif()

if(WASM)
  # The browser builds (D51): plain Emscripten, without Qt, the windows through the SDL backend of mne_viz
  if(NOT EMSCRIPTEN)
    message(FATAL_ERROR "WASM=ON needs Emscripten's toolchain: configure with emcmake cmake (scripts/wasm/wasm.sh)")
  endif()
  add_compile_definitions(WASMBUILD)
  # Threads: every object shares the threaded memory, so the pages need cross-origin isolation (COOP/COEP, the COI
  # service worker of scripts/wasm). em++ only advises that a growing memory is slower for JavaScript.
  add_compile_options(-pthread)
  add_link_options(-pthread -Wno-pthreads-mem-growth)
  # Exceptions are caught (e.g. Info::channel_type, std::expected::value) with Emscripten's JavaScript-based handling:
  # native WebAssembly exceptions would run the destructors of what the application keeps on the stack when
  # emscripten_set_main_loop hands its loop to the browser (mne_viz_sdl's SDLHost::run)
  add_compile_options(-fexceptions)
  add_link_options(-fexceptions)
  # Up to 4 GB of memory; 8 MB of stack for the main thread (Emscripten's 64 kB do not hold the fixed-size matrices of
  # Eigen) and 2 MB for every other thread, four of them started with the page
  add_link_options(-sALLOW_MEMORY_GROWTH=1 -sMAXIMUM_MEMORY=4GB -sSTACK_SIZE=8MB -sDEFAULT_PTHREAD_STACK_SIZE=2MB
                   -sPTHREAD_POOL_SIZE=4)
  set(BUILD_SHARED_LIBS OFF)
  # The windows of the browser builds; SDL3 is Emscripten's port
  set(BUILD_VIZ_SDL ON)
  set(NO_IPC ON)
endif()

if(NOT BUILD_SHARED_LIBS)
  add_compile_definitions(STATICBUILD)
endif()

# Static release builds: every function and object in its own section, and the linker drops the sections a program
# does not reference, so a program carries only what it uses (T13.7). Libraries register their backends only through
# the register functions a program calls, so nothing the program needs is dropped. Emscripten strips dead code itself.
option(MNE_DEAD_CODE_ELIMINATION "Drop unreferenced functions and data from the programs of static release builds" ON)
if(NOT BUILD_SHARED_LIBS AND MNE_DEAD_CODE_ELIMINATION AND NOT WASM)
  set(_mne_release_configs "$<CONFIG:Release,MinSizeRel,RelWithDebInfo>")
  if(MSVC)
    add_compile_options("$<${_mne_release_configs}:/Gy>" "$<${_mne_release_configs}:/Gw>")
    add_link_options("$<${_mne_release_configs}:/OPT:REF>" "$<${_mne_release_configs}:/OPT:ICF>")
  else()
    add_compile_options("$<${_mne_release_configs}:-ffunction-sections>" "$<${_mne_release_configs}:-fdata-sections>")
    if(APPLE)
      add_link_options("$<${_mne_release_configs}:LINKER:-dead_strip>")
    else()
      add_link_options("$<${_mne_release_configs}:LINKER:--gc-sections>")
    endif()
  endif()
  message(STATUS "[MNE-CPP] Static build: dead-code elimination in release configurations")
  unset(_mne_release_configs)
endif()

if(NO_IPC)
    add_compile_definitions(NO_IPC)
endif()

# Map MNE_LOG_LEVEL string to numeric compile definition
# 0=DEBUG, 1=INFO, 2=WARN, 3=CRIT, the values of mne::Log::Level
if(MNE_LOG_LEVEL STREQUAL "DEBUG")
    add_compile_definitions(MNE_LOG_LEVEL=0)
elseif(MNE_LOG_LEVEL STREQUAL "INFO")
    add_compile_definitions(MNE_LOG_LEVEL=1)
elseif(MNE_LOG_LEVEL STREQUAL "WARN")
    add_compile_definitions(MNE_LOG_LEVEL=2)
elseif(MNE_LOG_LEVEL STREQUAL "CRIT")
    add_compile_definitions(MNE_LOG_LEVEL=3)
else()
    message(WARNING "Unknown MNE_LOG_LEVEL '${MNE_LOG_LEVEL}', defaulting to INFO")
    add_compile_definitions(MNE_LOG_LEVEL=1)
endif()
message(STATUS "[MNE-CPP] Log level: ${MNE_LOG_LEVEL}")

# Map MNE_LOG_MODE to compile definition
if(MNE_LOG_MODE STREQUAL "FORMATTED")
    add_compile_definitions(MNE_LOG_MODE_FORMATTED)
endif()
message(STATUS "[MNE-CPP] Log mode: ${MNE_LOG_MODE}")

# NOTE: WITH_CODE_COV coverage flags are applied in src/libs/,
# src/apps/, and src/tools/ CMakeLists.txt so that gcov data
# is generated for libraries, applications, and CLI tools.

if(MSVC)
  # Sources and strings are UTF-8; Qt used to set this for the targets that linked it.
  add_compile_options(/EHsc /MP /utf-8)
  # getenv, strcpy, strncpy and the other standard C functions are fine to use.
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
  # The warnings Qt's qcompilerdetection.h switches off in every file that includes Qt, which until 3.0 was every
  # file of MNE-CPP: implicit narrowing (C4244, Eigen::Index to int all over the FIFF code, unchecked on the Clang
  # and GCC side too), members and bases without dll-interface (C4251, C4275), assignment in a condition (C4706)
  # and forcing a value to bool (C4800). The Qt-free libraries keep compiling under the same rules.
  add_compile_options(/wd4244 /wd4251 /wd4275 /wd4706 /wd4800)
  # C4324, a structure padded due to an alignment specifier, only reports what alignas asks for: the counters and
  # rings of the thread pool, the compiled graphs and the acquisition streams sit on cache lines of their own, so
  # threads do not share a line. MSVC reports it for every such type and for each template that holds one
  # (std::make_shared's control block, std::optional), where no pragma at our code reaches.
  add_compile_options(/wd4324)
endif()

# Warning policy. Enable a strict-but-reasonable warning set on our own sources
# and, when MNE_WARNINGS_AS_ERRORS is ON, promote them to errors so the build
# stays warning-free. /W4 is the highest practical MSVC level (/Wall is
# unusably noisy in system headers); -Wall -Wextra -Wpedantic is the equivalent
# strict baseline for GCC/Clang. Applied globally here; external and generated
# (moc/uic/rcc) sources compiled by their own targets are unaffected.
if(MSVC)
  add_compile_options(/W4)
  # C4702, unreachable code, is reported inside Qt's own qnumeric.h as well as
  # in our sources, and MSVC applies /W4 to third party headers too. Under /WX
  # that failed the build over code we do not own and cannot fix.
  #
  # Marking the dependency headers external does not help here: /external:W0
  # only affects includes that arrive via /external:I, and neither
  # add_compile_options(/external:W0) nor overriding
  # CMAKE_INCLUDE_SYSTEM_FLAG_CXX got Qt's include directory emitted that way,
  # because the Windows CI uses the Visual Studio generator, which writes
  # project files rather than command lines and ignores that variable.
  #
  # MSVC has no way to keep a single warning as a warning under /WX: the only
  # per-warning controls are /wd (off), /we (error), /wo (report once) and
  # /wN (level), and none of them exempt a warning from /WX. So C4702 has to be
  # disabled outright here. /WX below still applies to every other warning.
  #
  # Losing the diagnostic on Windows is acceptable because the same code is
  # checked on the Clang side below, where a warning can be kept non fatal, and
  # every developer build and the macOS CI leg compile with Clang. The thirteen
  # C4702 sites our sources used to have (a dead break after a return or an
  # abort inside a switch case) were removed rather than suppressed, so the
  # tree starts from zero.
  add_compile_options(/wd4702)
  if(MNE_WARNINGS_AS_ERRORS)
    add_compile_options(/WX)
  endif()
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
  # Qt's QSKIP/QVERIFY-family macros are declared variadic (kind, ...) but are
  # invariably called with no trailing argument, which -Wpedantic reports as a
  # C++20 extension. The non-conformance lives in Qt's headers, not our code,
  # and the project targets C++23, so silence only that one diagnostic
  # while keeping every other pedantic ISO check active.
  include(CheckCXXCompilerFlag)
  check_cxx_compiler_flag("-Wno-variadic-macro-arguments-omitted" HAVE_WNO_VARIADIC_MACRO_OMITTED)
  if(HAVE_WNO_VARIADIC_MACRO_OMITTED)
    add_compile_options(-Wno-variadic-macro-arguments-omitted)
  endif()

  # Unreachable code, the Clang counterpart of MSVC's C4702. It has to be asked
  # for explicitly, since -Wall -Wextra do not include it, and the plain
  # -Wunreachable-code spelling covers neither the dead-return nor the
  # dead-break case, so the aggressive variant is the one that actually reports
  # anything.
  #
  # Kept deliberately non fatal via -Wno-error=, so that new dead code is
  # pointed out on every build without a diagnostic we cannot fix in Qt's
  # headers being able to stop it. This is the only warning treated that way;
  # -Werror below still applies to everything else.
  check_cxx_compiler_flag("-Wunreachable-code-aggressive" HAVE_WUNREACHABLE_AGGRESSIVE)
  if(HAVE_WUNREACHABLE_AGGRESSIVE)
    add_compile_options(-Wunreachable-code-aggressive)
  endif()

  if(MNE_WARNINGS_AS_ERRORS)
    add_compile_options(-Werror)
    if(HAVE_WUNREACHABLE_AGGRESSIVE)
      add_compile_options(-Wno-error=unreachable-code-aggressive)
    endif()
  endif()
endif()
if(MNE_WARNINGS_AS_ERRORS)
  message(STATUS "[MNE-CPP] Treating compiler warnings as errors (MNE_WARNINGS_AS_ERRORS=ON)")
endif()

##==============================================================================
## Misc. settings

# Generate json file detailing project compilation. (Typically for LSPs)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# If no build type is specified, default to Release
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE "Release")
  message("-- [MNE-CPP] Build type not defined."
    "Using default value:"
    "${CMAKE_BUILD_TYPE}"
  )
endif()

if(NOT DEFINED CMAKE_BINARY_DIR)
  set(CMAKE_BINARY_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../build/${CMAKE_BUILD_TYPE})
endif()

if(NOT DEFINED BINARY_OUTPUT_DIRECTORY)
  set(BINARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/../out/${CMAKE_BUILD_TYPE})
  message(
    "-- [MNE-CPP] Build name not defined."
    " Using default value: ${BINARY_OUTPUT_DIRECTORY}"
  )
endif()

##==============================================================================
## Disallow in-source builds by default

if(${CMAKE_SOURCE_DIR} STREQUAL ${CMAKE_BINARY_DIR})
  if(NOT DEFINED FORCE_IN_SOURCE_BUILD)
    message(FATAL_ERROR
      "We disallow in-source builds by default because they are typically"
      " a bad idea."
      "\n Remove \"${CMAKE_SOURCE_DIR}/CMakeCache.txt\" and "
      "\"${CMAKE_SOURCE_DIR}/CMakeFiles\" and try again from another folder:"
      "\n "
      "\n mkdir build"
      "\n cmake -S . -B build"
      "\n "
      "\n If you are absolutely sure of what you are doing, you can pass in "
      "FORCE_IN_SOURCE_BUILD to CMake to force in-source building "
      "(not recommended!)"
    )
  endif()
endif()

##==============================================================================
## Qt: only the display libraries, applications, plugins, the windows of CLI tools and the QtTest tests need it

option(MNE_BUILD_QT "Build the Qt-based parts: display libraries, applications, plugins, tool windows and Qt tests/examples" ON)

if(MNE_BUILD_QT)
  # ── Pre-find all Qt components once ────────────────────────────────────────
  # Qt6::Gui (pulled in transitively by Widgets) checks for WrapVulkanHeaders
  # every time find_package(Qt6 …) is called.  Since 40+ subdirectory
  # CMakeLists.txt each call find_package, the warning
  #   "Could NOT find WrapVulkanHeaders (missing: Vulkan_INCLUDE_DIR)"
  # would be printed dozens of times.  Finding all required components here
  # makes the subdirectory calls no-ops and prints the warning at most once.

  # Define required Qt components for MNE-CPP (Qt6 only, no OpenGL, require GuiPrivate for QRhi)
  # Only modules a target requests (scripts/quality/audit_qt_modules.py --check), so a Qt without the others builds
  set(_MNE_QT_COMPONENTS Core Gui Widgets)
  list(APPEND _MNE_QT_COMPONENTS ShaderTools GuiPrivate)
  if(BUILD_TESTS)
    list(APPEND _MNE_QT_COMPONENTS Test)
  endif()
  set(QT_NO_PRIVATE_MODULE_WARNING ON)
  # Without Qt the Qt-based parts are skipped; a Qt that lacks a component MNE-CPP needs is an error.
  find_package(Qt6 QUIET COMPONENTS Core)
  if(Qt6_FOUND)
    find_package(Qt6 REQUIRED COMPONENTS ${_MNE_QT_COMPONENTS})
    # The subdirectories spell find_package(QT NAMES Qt6 Qt5) and Qt${QT_VERSION_MAJOR}::...
    find_package(QT NAMES Qt6 REQUIRED COMPONENTS Core)
    message(STATUS "[MNE-CPP] Qt ${Qt6_VERSION} found in ${Qt6_DIR}")
  else()
    message(WARNING
      "[MNE-CPP] Qt 6 was not found, so MNE_BUILD_QT is switched off for this configuration: only the "
      "Qt-free libraries, the CLI tools, their examples and tests are built. To build the display libraries, "
      "applications, plugins and the windows of the CLI tools as well, put Qt 6 on CMAKE_PREFIX_PATH (./init.sh "
      "downloads it). "
      "Pass -DMNE_BUILD_QT=OFF to build without Qt on purpose.")
    set(MNE_BUILD_QT OFF)
  endif()
  unset(_MNE_QT_COMPONENTS)
endif()

if(NOT MNE_BUILD_QT)
  message(STATUS "[MNE-CPP] MNE_BUILD_QT is OFF: building the Qt-free libraries, CLI tools, examples and tests only "
                 "(no mne_viz_qt, applications, plugins, Qt tool windows or QtTest tests)")
endif()

# CMAKE_INSTALL_RPATH_USE_LINK_PATH skips directories inside the project, such as the Qt init.sh downloads into src/3rdparty
set(MNE_QT_RPATH "")
if(MNE_BUILD_QT AND NOT WIN32 AND NOT WASM)
  get_filename_component(_mne_qt_lib_dir "${QT_DIR}/../.." ABSOLUTE)
  string(FIND "${_mne_qt_lib_dir}/" "${CMAKE_SOURCE_DIR}/" _mne_qt_pos)
  if(_mne_qt_pos EQUAL 0)
    set(MNE_QT_RPATH "${_mne_qt_lib_dir}")
  endif()
  unset(_mne_qt_lib_dir)
  unset(_mne_qt_pos)
endif()

##==============================================================================
## Save git hash for project

set(MNE_GIT_HASH_SHORT "No git hash")
set(MNE_GIT_HASH_LONG "No git hash")

execute_process(
  COMMAND git log -1 --format=%h
  OUTPUT_VARIABLE MNE_GIT_HASH_SHORT
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  OUTPUT_STRIP_TRAILING_WHITESPACE)
execute_process(
  COMMAND git log -1 --format=%H
  OUTPUT_VARIABLE MNE_GIT_HASH_LONG
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  OUTPUT_STRIP_TRAILING_WHITESPACE)

##==============================================================================
## Define resource directory (before subdirectories so they can use it)

set(PROJECT_RESOURCES_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../resources)

##==============================================================================
## Eigen dependency

set(MNE_CPP_EIGEN_VERSION "5.0.1" CACHE STRING "Preferred Eigen package version for MNE-CPP.")
set(MNE_CPP_PREBUILT_EIGEN_DIR "${PROJECT_SOURCE_DIR}/3rdparty/eigen"
    CACHE PATH "Location of a prebuilt Eigen package prepared by the init scripts or CI helpers.")

find_package(Eigen3 ${MNE_CPP_EIGEN_VERSION} QUIET NO_MODULE
    HINTS
        "${MNE_CPP_PREBUILT_EIGEN_DIR}"
        "${PROJECT_SOURCE_DIR}/3rdparty/eigen-${MNE_CPP_EIGEN_VERSION}-install")

if(TARGET Eigen3::Eigen)
    if(DEFINED Eigen3_DIR AND NOT Eigen3_DIR STREQUAL "")
        get_filename_component(MNE_CPP_EIGEN_PACKAGE_ROOT "${Eigen3_DIR}/../../.." ABSOLUTE)
        message(STATUS "[MNE-CPP] Using Eigen package from ${MNE_CPP_EIGEN_PACKAGE_ROOT}")
    else()
        message(STATUS "[MNE-CPP] Using Eigen package found via CMake package discovery.")
    endif()
else()
    message(FATAL_ERROR
        "Could not find Eigen3 ${MNE_CPP_EIGEN_VERSION}.\n"
        "Run ./init.sh (or .\\init.bat on Windows) to fetch the MNE-CPP-maintained dependency artifacts,\n"
        "or install Eigen ${MNE_CPP_EIGEN_VERSION} on your system and set CMAKE_PREFIX_PATH accordingly."
    )
endif()

##==============================================================================
## ONNX Runtime dependency (optional)

if(USE_ONNXRUNTIME)
    set(MNE_CPP_ONNXRUNTIME_VERSION "1.31.0" CACHE STRING "Preferred ONNX Runtime version for MNE-CPP.")
    set(MNE_CPP_PREBUILT_ONNXRUNTIME_DIR "${PROJECT_SOURCE_DIR}/3rdparty/onnxruntime"
        CACHE PATH "Location of the extracted ONNX Runtime package.")

    # Propagate as CMake variable so FindOnnxRuntime.cmake can pick it up
    if(NOT DEFINED ONNXRUNTIME_ROOT_DIR)
        if(DEFINED ENV{ONNXRUNTIME_ROOT_DIR})
            set(ONNXRUNTIME_ROOT_DIR "$ENV{ONNXRUNTIME_ROOT_DIR}")
        else()
            set(ONNXRUNTIME_ROOT_DIR "${MNE_CPP_PREBUILT_ONNXRUNTIME_DIR}")
        endif()
    endif()

    list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../cmake")

    # Try the native onnxruntime CMake config first, then our FindOnnxRuntime module.
    find_package(onnxruntime ${MNE_CPP_ONNXRUNTIME_VERSION} QUIET CONFIG
        HINTS "${MNE_CPP_PREBUILT_ONNXRUNTIME_DIR}")

    if(NOT onnxruntime_FOUND)
        find_package(OnnxRuntime QUIET
            HINTS "${MNE_CPP_PREBUILT_ONNXRUNTIME_DIR}")
    endif()

    if(TARGET onnxruntime::onnxruntime)
        # The native ONNX Runtime config sets INTERFACE_INCLUDE_DIRECTORIES to
        # include/onnxruntime, but the actual headers live in include/.
        # Correct the path so #include <onnxruntime_cxx_api.h> works.
        get_target_property(_ort_inc onnxruntime::onnxruntime INTERFACE_INCLUDE_DIRECTORIES)
        if(_ort_inc AND NOT EXISTS "${_ort_inc}/onnxruntime_cxx_api.h")
            get_filename_component(_ort_inc_parent "${_ort_inc}" DIRECTORY)
            if(EXISTS "${_ort_inc_parent}/onnxruntime_cxx_api.h")
                set_target_properties(onnxruntime::onnxruntime PROPERTIES
                    INTERFACE_INCLUDE_DIRECTORIES "${_ort_inc_parent}")
            endif()
        endif()
        message(STATUS "[MNE-CPP] ONNX Runtime found (target onnxruntime::onnxruntime)")
    elseif(TARGET OnnxRuntime::OnnxRuntime)
        # Our FindOnnxRuntime module found it; create the canonical alias.
        if(NOT TARGET onnxruntime::onnxruntime)
            add_library(onnxruntime::onnxruntime ALIAS OnnxRuntime::OnnxRuntime)
        endif()
        message(STATUS "[MNE-CPP] ONNX Runtime found via FindOnnxRuntime module")
    else()
        message(WARNING
            "[MNE-CPP] USE_ONNXRUNTIME=ON but ONNX Runtime was not found.\n"
            "Run ./src/3rdparty/init.sh --onnxruntime-version ${MNE_CPP_ONNXRUNTIME_VERSION}\n"
            "or download the ONNX Runtime release into ${MNE_CPP_PREBUILT_ONNXRUNTIME_DIR}.\n"
            "mne_ml_onnx, the ONNX Runtime backend of the ml library, will not be built."
        )
    endif()
endif()

##==============================================================================
## Add subdirectories

add_subdirectory(libs)

# mne_add_browser_page(): the page of a program in the browser (WASM, D51)
include(${CMAKE_CURRENT_SOURCE_DIR}/../cmake/MneBrowserPage.cmake)

# mne_add_application(): an application on the shared frame of mne_viz, one registration file per window backend built
include(${CMAKE_CURRENT_SOURCE_DIR}/../cmake/MneApplication.cmake)

# The applications (with their plugins) are Qt programs, but for MNE Scan 3.0's acquisition service, which builds
# without Qt (apps/CMakeLists.txt). The CLI tools are not: a tool uses Qt only for a window it opens, and without Qt
# it is built without that window.
if(BUILD_APPLICATIONS)
  add_subdirectory(apps)
endif()

if(BUILD_APPLICATIONS AND BUILD_TOOLS)
  add_subdirectory(tools)
endif()

if(BUILD_EXAMPLES)
  add_subdirectory(examples)
endif()


if(BUILD_TESTS)
  add_subdirectory(tests)
endif()

if(WIN32)
  enable_language(RC)
  include(${CMAKE_CURRENT_SOURCE_DIR}/../cmake/MneVersionInfo.cmake)
  mne_add_windows_version_info(${CMAKE_CURRENT_SOURCE_DIR} ${MNE_CPP_VERSION})
endif()

##==============================================================================
## CMake package config for find_package(MNE-CPP) — SDK discovery
## (Not applicable for WASM builds which use a bundled Eigen target and
##  Qt-generated resource targets that cannot be exported.)

if(NOT WASM)

include(CMakePackageConfigHelpers)

# The SDK archives bring the Eigen package MNE-CPP was built with; package managers (vcpkg, conda) provide Eigen
# as a package of its own and turn this off.
option(MNE_CPP_INSTALL_EIGEN "Install the Eigen package MNE-CPP is built with into the SDK (component sdk)" ON)

if(MNE_CPP_INSTALL_EIGEN AND DEFINED MNE_CPP_EIGEN_PACKAGE_ROOT)
    if(EXISTS "${MNE_CPP_EIGEN_PACKAGE_ROOT}/include/eigen3")
        install(DIRECTORY "${MNE_CPP_EIGEN_PACKAGE_ROOT}/include/eigen3"
            DESTINATION include
            COMPONENT sdk
        )
    endif()

    if(EXISTS "${MNE_CPP_EIGEN_PACKAGE_ROOT}/share/eigen3")
        install(DIRECTORY "${MNE_CPP_EIGEN_PACKAGE_ROOT}/share/eigen3"
            DESTINATION share
            COMPONENT sdk
        )
    endif()

    if(EXISTS "${MNE_CPP_EIGEN_PACKAGE_ROOT}/share/pkgconfig/eigen3.pc")
        install(FILES "${MNE_CPP_EIGEN_PACKAGE_ROOT}/share/pkgconfig/eigen3.pc"
            DESTINATION share/pkgconfig
            COMPONENT sdk
        )
    endif()
endif()

# Per library (by its name without the mne_ prefix, which is also its component and its imported target
# MNE-CPP::<name>): the MNE-CPP libraries, Qt modules and Eigen it links, so that MNE-CPPConfig.cmake finds only
# what the requested COMPONENTS need. Libraries that are not exported (MNE_NOT_EXPORTED) are no components.
set(MNECPP_LIBRARIES "")
set(MNECPP_COMPONENT_MAP "")
get_property(_mnecpp_dirs DIRECTORY libs PROPERTY SUBDIRECTORIES)
foreach(_dir IN LISTS _mnecpp_dirs)
    get_property(_targets DIRECTORY "${_dir}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(_t IN LISTS _targets)
        get_target_property(_type ${_t} TYPE)
        get_target_property(_not_exported ${_t} MNE_NOT_EXPORTED)
        if(NOT _type MATCHES "^(STATIC|SHARED|MODULE)_LIBRARY$" OR _not_exported OR NOT _t MATCHES "^mne_(.+)$")
            continue()
        endif()
        set(_name ${CMAKE_MATCH_1})
        get_target_property(_links ${_t} LINK_LIBRARIES)
        set(_mne "")
        set(_qt "")
        set(_eigen OFF)
        set(_packages "")
        foreach(_l IN LISTS _links)
            if(_l MATCHES "^mne_(.+)$")
                list(APPEND _mne ${CMAKE_MATCH_1})
            elseif(_l MATCHES "^MNE-CPP::(.+)$")
                list(APPEND _mne ${CMAKE_MATCH_1})
            elseif(_l MATCHES "^Qt[0-9]*::(.+)$")
                list(APPEND _qt ${CMAKE_MATCH_1})
            elseif(_l STREQUAL "Eigen3::Eigen")
                set(_eigen ON)
            elseif(_l MATCHES "^SDL3::")
                list(APPEND _packages SDL3)
            elseif(_l STREQUAL "LAPACK::LAPACK")
                list(APPEND _packages LAPACK)
            elseif(_l STREQUAL "ZLIB::ZLIB")
                list(APPEND _packages ZLIB)
            endif()
        endforeach()
        list(REMOVE_DUPLICATES _mne)
        list(REMOVE_DUPLICATES _qt)
        list(APPEND MNECPP_LIBRARIES ${_name})
        # Each library's own targets file, in the component of its headers (cmake/MneLibraryExport.cmake)
        install(EXPORT ${_t}Targets
            FILE ${_t}Targets.cmake
            NAMESPACE MNE-CPP::
            DESTINATION lib/cmake/MNE-CPP
            COMPONENT ${_t}_sdk
        )
        string(APPEND MNECPP_COMPONENT_MAP
            "set(_mnecpp_libs_${_name} ${_mne})\nset(_mnecpp_qt_${_name} ${_qt})\nset(_mnecpp_eigen_${_name} ${_eigen})\nset(_mnecpp_packages_${_name} ${_packages})\n")
    endforeach()
endforeach()
unset(_mnecpp_dirs)
# A static library brings the packages it links privately to its consumers: SDL3 (mne_viz_sdl, built only where
# SDL3 was found) and ZLIB (mne_base)
set(MNECPP_STATIC_SDK OFF)
if(NOT BUILD_SHARED_LIBS)
    set(MNECPP_STATIC_SDK ON)
endif()
set(MNECPP_QT_PACKAGE "")
if(MNE_BUILD_QT)
    set(MNECPP_QT_PACKAGE Qt${QT_VERSION_MAJOR})
endif()

# Generate MNE-CPPConfig.cmake from template
configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/packaging/MNECPPConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/MNE-CPPConfig.cmake"
    INSTALL_DESTINATION lib/cmake/MNE-CPP
)

# Generate version file for find_package(MNE-CPP 2.1.0)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/MNE-CPPConfigVersion.cmake"
    VERSION ${MNE_CPP_VERSION}
    COMPATIBILITY SameMajorVersion
)

# Install the config and version files
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/MNE-CPPConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/MNE-CPPConfigVersion.cmake"
    DESTINATION lib/cmake/MNE-CPP
    COMPONENT sdk
)

endif() # NOT WASM

  
##==============================================================================
## Add symbolic links to project resources folder

set(OUTPUT_RESOURCES_DIR ${BINARY_OUTPUT_DIRECTORY}/resources)

cmake_path(
  NORMAL_PATH     PROJECT_RESOURCES_DIR
  OUTPUT_VARIABLE PROJECT_RESOURCES_DIR
)

cmake_path(
  NORMAL_PATH     OUTPUT_RESOURCES_DIR
  OUTPUT_VARIABLE OUTPUT_RESOURCES_DIR
)

message(STATUS "PROJECT_RESOURCES_DIR=${PROJECT_RESOURCES_DIR}")
message(STATUS "OUTPUT_RESOURCES_DIR=${OUTPUT_RESOURCES_DIR}")

execute_process(
  COMMAND ${CMAKE_COMMAND} -E make_directory ${BINARY_OUTPUT_DIRECTORY}
)
if(WIN32)
  execute_process(
    COMMAND ${CMAKE_COMMAND} -E copy_directory
    ${PROJECT_RESOURCES_DIR} ${OUTPUT_RESOURCES_DIR}
  )
else()
  execute_process(
    COMMAND ${CMAKE_COMMAND} -E create_symlink
    ${PROJECT_RESOURCES_DIR} ${OUTPUT_RESOURCES_DIR}
  )
endif()
