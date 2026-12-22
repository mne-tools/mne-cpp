# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# mne_viz_sdl is the SDL3 backend of mne_viz: SDL windows and input, frames drawn with the SDL3 GPU API (Metal,
# Direct3D 12, Vulkan) or, without a GPU, by the software renderer.

cmake_minimum_required(VERSION 3.14)
project(mne_viz_sdl LANGUAGES CXX)

if(EMSCRIPTEN)
  # SDL3 of Emscripten's ports (-sUSE_SDL=3, the threaded variant with -pthread), built into Emscripten's cache on
  # first use: the browser builds draw through it into the canvas (D51)
  if(NOT TARGET SDL3::SDL3)
    add_library(SDL3::SDL3 INTERFACE IMPORTED)
    set_target_properties(SDL3::SDL3 PROPERTIES INTERFACE_COMPILE_OPTIONS "-sUSE_SDL=3" INTERFACE_LINK_LIBRARIES "-sUSE_SDL=3")
  endif()
else()
  # The pinned SDL3 (SDL_VERSION of src/3rdparty/external_deps.env, D65) as scripts/ci/download_toolchain.sh/.bat
  # --kind sdl unpack it: SDL3_DIR names it in CI, src/3rdparty/sdl/<linkage> is where init.sh --with-sdl puts it
  if(BUILD_SHARED_LIBS)
    set(_sdl_linkage dynamic)
  else()
    set(_sdl_linkage static)
  endif()
  find_package(SDL3 CONFIG QUIET HINTS "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../3rdparty/sdl/${_sdl_linkage}")
  if(NOT SDL3_FOUND)
    message(WARNING "mne_viz_sdl: SDL3 not found, the SDL backend is skipped (set SDL3_DIR or CMAKE_PREFIX_PATH)")
    return()
  endif()
  message(STATUS "mne_viz_sdl: SDL3 ${SDL3_VERSION} from ${SDL3_DIR}")
endif()

# The backend is a host (SDLHost: windows, input, run loop), a GPUFrame renderer (SDLGPURenderer on the SDL3 GPU API,
# SDLOffscreenRenderer without a window) and the host services (pointer shapes, clipboard, input methods), as every
# backend of mne_viz (scripts/quality/check_backend_structure.py), and the tray icon (SDL_CreateTray) of programs
# without a window
set(SOURCES
  host/sdl_host.cpp
  renderer/sdl_gpu_renderer.cpp
  renderer/sdl_offscreen_renderer.cpp
  services/sdl_host_services.cpp
  services/sdl_mac_menus.cpp
  services/sdl_tray.cpp
)

# The public headers: free of SDL, so that consumers use SDL only through mne_viz_sdl
set(HEADERS
  viz_sdl.h
  viz_sdl_global.h
  host/sdl_host.h
  renderer/sdl_offscreen_renderer.h
  services/sdl_tray.h
)

# Internal: SDLGPURenderer records into SDL command buffers of the hosts and the offscreen renderer; the precompiled
# shaders and the host services
set(PRIVATE_HEADERS
  renderer/sdl_gpu_renderer.h
  renderer/sdl_gpu_shaders.h
  services/sdl_host_services.h
  services/sdl_mac_menus.h
  services/sdl_tray_p.h
)

# The shaders of SDLGPURenderer, precompiled from viz/gpu/shaders by scripts/viz/generate_sdl_shaders.py (SPIR-V, MSL
# and DXIL, with glslang and SDL_shadercross)
set(GENERATED
  renderer/sdl_gpu_shaders.inc
)

# In the browser: the file picker, downloads, the clipboard and the end of the application through the page
if(EMSCRIPTEN)
  list(APPEND SOURCES services/sdl_browser_services.cpp)
  list(APPEND PRIVATE_HEADERS services/sdl_browser_services.h)
endif()

add_library(${PROJECT_NAME} ${SOURCES} ${HEADERS} ${PRIVATE_HEADERS} ${GENERATED})
if(WITH_SDL_CODE_COV AND NOT WITH_CODE_COV)
  if(APPLE)
    target_compile_options(${PROJECT_NAME} PRIVATE -fprofile-instr-generate -fcoverage-mapping)
    target_link_options(${PROJECT_NAME} PRIVATE -fprofile-instr-generate)
  else()
    target_compile_options(${PROJECT_NAME} PRIVATE --coverage -O1 -g)
    target_link_options(${PROJECT_NAME} PRIVATE --coverage)
  endif()
endif()
include(${CMAKE_CURRENT_LIST_DIR}/../../../../../../cmake/MneWarnings.cmake)
mne_warn_on_narrowing(${PROJECT_NAME})

target_include_directories(${PROJECT_NAME} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../../../..> $<INSTALL_INTERFACE:include>)

# The public headers include mne_viz; SDL stays private. The only target that links SDL3::SDL3
# (scripts/quality/check_headers.py checks it): applications, examples and the SDK use SDL through mne_viz_sdl
target_link_libraries(${PROJECT_NAME} PUBLIC mne_viz PRIVATE SDL3::SDL3)
# The tray icon marks its image a template image of the menu bar through the Objective-C runtime; the menu bar of
# macOS is made with AppKit (NSMenu), which every Mac has (D65)
if(APPLE AND NOT IOS)
  enable_language(OBJCXX)
  target_sources(${PROJECT_NAME} PRIVATE services/sdl_mac_menus_appkit.mm)
  set_source_files_properties(services/sdl_mac_menus_appkit.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc" SKIP_PRECOMPILE_HEADERS ON)
  if(NOT TARGET Apple::AppKit)
    add_library(Apple::AppKit INTERFACE IMPORTED)
    set_target_properties(Apple::AppKit PROPERTIES INTERFACE_LINK_LIBRARIES "-framework AppKit")
  endif()
  target_link_libraries(${PROJECT_NAME} PRIVATE objc Apple::AppKit)
elseif(APPLE)
  target_link_libraries(${PROJECT_NAME} PRIVATE objc)
endif()

target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_VIZ_SDL_LIBRARY)

# The page's side of the browser host services, a JavaScript library linked into every program with mne_viz_sdl. A
# link flag among the link libraries, not a link option: a static library that links mne_viz_sdl privately passes its
# link libraries on to the program ($<LINK_ONLY>), its link options not
if(EMSCRIPTEN)
  target_link_libraries(${PROJECT_NAME} INTERFACE "--js-library=${CMAKE_CURRENT_SOURCE_DIR}/services/sdl_browser_services.js")
endif()

if(NOT BUILD_SHARED_LIBS)
  target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

# A shared SDL3 goes next to mne_viz_sdl, as ONNX Runtime next to mne_ml_onnx: the programs of the build tree and the
# release packages (scripts/deploy, which ship lib/ and bin/) load the SDL3 they were built with, under its soname
if(TARGET SDL3::SDL3-shared)
  get_target_property(_sdl_library SDL3::SDL3-shared IMPORTED_LOCATION_RELEASE)
  get_target_property(_sdl_soname SDL3::SDL3-shared IMPORTED_SONAME_RELEASE)
  if(NOT _sdl_library)
    get_target_property(_sdl_library SDL3::SDL3-shared IMPORTED_LOCATION)
    get_target_property(_sdl_soname SDL3::SDL3-shared IMPORTED_SONAME)
  endif()
  if(_sdl_library)
    if(_sdl_soname)
      get_filename_component(_sdl_name "${_sdl_soname}" NAME)
    else()
      get_filename_component(_sdl_name "${_sdl_library}" NAME)
    endif()
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_sdl_library}" "$<TARGET_FILE_DIR:${PROJECT_NAME}>/${_sdl_name}"
      COMMENT "Copying SDL3: ${_sdl_library}")
    if(WIN32)
      install(FILES "${_sdl_library}" DESTINATION bin RENAME "${_sdl_name}" COMPONENT ${PROJECT_NAME})
    else()
      install(FILES "${_sdl_library}" DESTINATION lib RENAME "${_sdl_name}" COMPONENT ${PROJECT_NAME})
    endif()
  endif()
endif()

# Exported as MNE-CPP::viz_sdl; MNE-CPPConfig.cmake looks for SDL3 when a static mne_viz_sdl is requested
set(MNECPP_SDL3_DIR "${SDL3_DIR}" CACHE INTERNAL "SDL3 package of mne_viz_sdl, a hint for the SDK's consumers")
install(TARGETS ${PROJECT_NAME} ${MNE_CPP_EXPORT_SET}
    RUNTIME DESTINATION bin COMPONENT ${PROJECT_NAME}
    LIBRARY DESTINATION lib COMPONENT ${PROJECT_NAME}
    ARCHIVE DESTINATION lib COMPONENT ${PROJECT_NAME}_sdk
)

# Install public headers for SDK
foreach(_header ${HEADERS})
    get_filename_component(_dir "${_header}" DIRECTORY)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/${_header}"
        DESTINATION include/mne/viz/backends/sdl/${_dir}
        COMPONENT ${PROJECT_NAME}_sdk
    )
endforeach()
