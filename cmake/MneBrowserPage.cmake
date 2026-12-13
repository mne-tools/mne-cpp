# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#[=======================================================================[.rst:
MneBrowserPage
--------------

The page of an MNE-CPP program in the browser (D51): the program is built with
Emscripten, without Qt, and draws through the SDL backend of ``mne_viz`` into
the canvas of its page.

.. command:: mne_add_browser_page

  ::

    mne_add_browser_page(<target>
        TITLE <title> [SHORT_NAME <name>] [DESCRIPTION <text>]
        [ICON <png 1024x1024>]
        [RESOURCES <dir>...])

  In WebAssembly builds (``WASM``) writes beside ``<target>.js`` and
  ``<target>.wasm``: the page ``<target>.html`` (``scripts/wasm/shell.html.in``:
  the canvas, a loading screen, the settings in IndexedDB), the web app manifest
  ``<target>.webmanifest`` (installable as a PWA), the icon (``ICON``, by
  default the brain of MNE-CPP), the MNE-CPP logo
  and ``coi-serviceworker.js``, which isolates the page (COOP/COEP) for the
  threads. ``RESOURCES`` are folders or files below ``resources/`` (e.g.
  ``general/selectionGroups``), preloaded into ``/resources`` of the in-memory
  file system, where ``mne::resource_path()`` finds them (``<target>.data``).
  Outside WebAssembly builds it does nothing.
#]=======================================================================]

set(_MNE_BROWSER_PAGE_DIR "${CMAKE_CURRENT_LIST_DIR}/../scripts/wasm")

function(mne_add_browser_page target)
    if(NOT WASM)
        return()
    endif()
    cmake_parse_arguments(PAGE "" "TITLE;SHORT_NAME;DESCRIPTION;ICON" "RESOURCES" ${ARGN})
    if(NOT PAGE_TITLE)
        message(FATAL_ERROR "mne_add_browser_page(${target}): TITLE is missing")
    endif()
    if(NOT PAGE_SHORT_NAME)
        set(PAGE_SHORT_NAME "${PAGE_TITLE}")
    endif()
    if(NOT PAGE_DESCRIPTION)
        set(PAGE_DESCRIPTION "${PAGE_TITLE}, part of MNE-CPP, in the browser")
    endif()
    if(NOT PAGE_ICON OR NOT EXISTS "${PAGE_ICON}")
        set(PAGE_ICON "${_MNE_BROWSER_PAGE_DIR}/../../src/apps/mne_launcher/app/resources/images/appIcons/icon_mne_launcher_1024x1024.png")
    endif()

    set(MNE_PAGE_NAME ${target})
    set(MNE_PAGE_SCRIPT ${target}.js)
    set(MNE_PAGE_TITLE "${PAGE_TITLE}")
    set(MNE_PAGE_SHORT_NAME "${PAGE_SHORT_NAME}")
    set(MNE_PAGE_DESCRIPTION "${PAGE_DESCRIPTION}")
    set(MNE_PAGE_ICON ${target}.png)
    set(page "${CMAKE_BINARY_DIR}/generated/${target}/browser")
    configure_file("${_MNE_BROWSER_PAGE_DIR}/shell.html.in" "${page}/${target}.html" @ONLY)
    configure_file("${_MNE_BROWSER_PAGE_DIR}/manifest.webmanifest.in" "${page}/${target}.webmanifest" @ONLY)
    configure_file("${PAGE_ICON}" "${page}/${target}.png" COPYONLY)
    configure_file("${_MNE_BROWSER_PAGE_DIR}/coi-serviceworker.js" "${page}/coi-serviceworker.js" COPYONLY)
    configure_file("${PROJECT_RESOURCES_DIR}/design/logos/MNE-CPP_Logo.svg" "${page}/mne-cpp-logo.svg" COPYONLY)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${page}" "$<TARGET_FILE_DIR:${target}>"
        COMMENT "The page of ${target} in the browser"
        VERBATIM)

    # The settings in IndexedDB (IDBFS), the file system for the page's script; only the browser runs the program
    target_link_options(${target} PRIVATE -lidbfs.js -sENVIRONMENT=web,worker "-sEXPORTED_RUNTIME_METHODS=FS,addRunDependency,removeRunDependency")
    foreach(folder IN LISTS PAGE_RESOURCES)
        target_link_options(${target} PRIVATE "--preload-file=${PROJECT_RESOURCES_DIR}/${folder}@/resources/${folder}")
    endforeach()
endfunction()
