# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#[=======================================================================[.rst:
MneApplication
--------------

Builds an MNE-CPP application on the shared application frame of ``mne_viz``
(``viz/app``, D49): one executable whose window runs in the backend chosen at
run time (``--backend qt|sdl``, D43).

.. command:: mne_add_application

  ::

    mne_add_application(<target>
        SOURCES <file>...
        [WINDOWS_ICON <file.ico>] [MACOS_ICON <file.icns>] [MACOS_LAYERED_ICON <name.icon>]
        [BUNDLE_NAME <name> BUNDLE_IDENTIFIER <id>]
        [DOCUMENT_NAME <name> DOCUMENT_EXTENSIONS <ext>...]
        [BACKENDS <backend>...]
        [BROWSER_ICON <png>] [BROWSER_RESOURCES <dir>...]
        [INSTALL_DESTINATION <dir> | NO_INSTALL])

  Makes the console executable ``<target>`` from ``SOURCES``, links ``mne_viz``
  and the window backends that are built - ``mne_viz_qt`` with Qt
  (``MNE_BUILD_QT``), then ``mne_viz_sdl`` - and compiles one registration file
  per backend, generated from ``MneApplicationBackend.cpp.in``, plus the table
  ``mne::viz::application_backends()`` of them (``MneApplicationBackends.cpp.in``,
  the default first), with ``mne::viz::application_trays()``, each backend's
  ``make_tray_icon()``. ``BACKENDS`` (e.g. ``sdl``) builds only those named,
  e.g. for an application that must stay Qt-free (MNE Launcher, D63). The registrations call the generic
  ``mne::viz::<backend>::make_workbench_host()`` of the backend library, so the
  logic of an application has no conditional on the backends. The generated
  files lie in ``${CMAKE_BINARY_DIR}/generated/<target>``, outside ``src/``, so
  the coverage report does not count them. Without any backend the executable
  runs headless only.

  ``WINDOWS_ICON`` is the icon resource of the Windows executable and
  ``MACOS_ICON`` the icon of the macOS bundle (``CFBundleIconFile``, the icon
  of macOS 14 and 15). ``MACOS_LAYERED_ICON`` is the Icon Composer document
  (``<name>.icon``, scripts/packaging/make_launcher_icons.py) from which macOS
  26 and later draw the icon in every appearance (light, dark, tinted, clear):
  where Xcode's ``actool`` (26 or newer) exists, it is compiled into the
  bundle's ``Contents/Resources/Assets.car`` and named by ``CFBundleIconName``;
  without it (Command Line Tools only) the bundle carries the ``.icns`` alone. With
  ``BUNDLE_NAME`` and ``BUNDLE_IDENTIFIER``, an application built with a window
  backend (Qt or SDL) is the app bundle ``<target>.app`` on macOS
  (``BUILD_MAC_APP_BUNDLE``) with the
  Info.plist of ``MneApplicationInfo.plist.in``, and ``bin/<target>`` links to
  its executable, also when installed. With ``DOCUMENT_NAME`` and
  ``DOCUMENT_EXTENSIONS`` (e.g. ``fif stc mgz``) the bundle declares itself the
  default viewer of these files (``CFBundleDocumentTypes``), so Finder opens them
  in it on a double click; the files reach the window as dropped files. The
  executable is installed into
  ``INSTALL_DESTINATION`` (``bin`` by default) unless ``NO_INSTALL`` is given.
  The target property ``MNE_APPLICATION_BACKENDS`` lists the backends built.

  In WebAssembly builds (``WASM``) the application is a page in the browser
  with the SDL backend (D51, ``mne_add_browser_page()``): titled
  ``BUNDLE_NAME``, with the icon ``BROWSER_ICON`` (a PNG of 1024 x 1024, by
  default the brain of MNE-CPP) and the folders ``BROWSER_RESOURCES`` below
  ``resources/`` preloaded.

.. command:: mne_embed_resource

  ::

    mne_embed_resource(<target> FILE <file> FUNCTION <namespace::name>)

  Compiles the bytes of ``FILE`` into ``<target>``: a generated source defines
  ``std::span<const std::uint8_t> <namespace::name>()``, e.g. the PNG of an
  application's icon for ``ApplicationDescription::icon_png``, so the window
  shows it without looking for resource files (also in WebAssembly). The source
  is generated again when ``FILE`` changes and lies in
  ``${CMAKE_BINARY_DIR}/generated/<target>``.
#]=======================================================================]

set(_MNE_APPLICATION_TEMPLATES "${CMAKE_CURRENT_LIST_DIR}")

# Xcode's actool, which compiles the Icon Composer documents of the app bundles (MACOS_LAYERED_ICON); it reads them
# from Xcode 26 on. Empty without it, e.g. with the Command Line Tools only.
function(_mne_find_actool)
    if(DEFINED MNE_ACTOOL)
        return()
    endif()
    set(actool "")
    execute_process(COMMAND xcrun --find actool OUTPUT_VARIABLE found ERROR_QUIET RESULT_VARIABLE result OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(result EQUAL 0 AND EXISTS "${found}")
        execute_process(COMMAND "${found}" --version OUTPUT_VARIABLE version ERROR_QUIET)
        string(REGEX MATCH "<key>short-bundle-version</key>[ \t\r\n]*<string>([0-9]+)" _ "${version}")
        if(CMAKE_MATCH_1 GREATER_EQUAL 26)
            set(actool "${found}")
        endif()
    endif()
    if(actool)
        message(STATUS "macOS application icons: Icon Composer documents compiled with ${actool}")
    else()
        message(STATUS "macOS application icons: the .icns only (no actool of Xcode 26 or newer; macOS 26 shows them on a grey plate)")
    endif()
    set(MNE_ACTOOL "${actool}" CACHE FILEPATH "actool of Xcode 26 or newer, compiles the Icon Composer icons of the app bundles; empty: the .icns only")
endfunction()

function(mne_add_application target)
    cmake_parse_arguments(APP "NO_INSTALL" "WINDOWS_ICON;MACOS_ICON;MACOS_LAYERED_ICON;BUNDLE_NAME;BUNDLE_IDENTIFIER;INSTALL_DESTINATION;DOCUMENT_NAME;BROWSER_ICON" "SOURCES;DOCUMENT_EXTENSIONS;BACKENDS;BROWSER_RESOURCES" ${ARGN})
    if(NOT APP_SOURCES)
        message(FATAL_ERROR "mne_add_application(${target}): SOURCES are missing")
    endif()
    add_executable(${target} ${APP_SOURCES})
    target_link_libraries(${target} PRIVATE mne_viz)

    # The default backend comes first: qt when built with Qt, else sdl; BACKENDS keeps only those named
    if(NOT APP_BACKENDS)
        set(APP_BACKENDS qt sdl)
    endif()
    set(backends)
    if(MNE_BUILD_QT AND TARGET mne_viz_qt AND "qt" IN_LIST APP_BACKENDS)
        list(APPEND backends qt)
        target_link_libraries(${target} PRIVATE mne_viz_qt)
    endif()
    if(TARGET mne_viz_sdl AND "sdl" IN_LIST APP_BACKENDS)
        list(APPEND backends sdl)
        target_link_libraries(${target} PRIVATE mne_viz_sdl)
    endif()
    set(generated "${CMAKE_BINARY_DIR}/generated/${target}")
    set(MNE_APPLICATION_TARGET ${target})
    set(MNE_APPLICATION_BACKEND_DECLARATIONS "")
    set(MNE_APPLICATION_BACKEND_ENTRIES "")
    set(MNE_APPLICATION_TRAY_ENTRIES "")
    foreach(MNE_APPLICATION_BACKEND IN LISTS backends)
        configure_file("${_MNE_APPLICATION_TEMPLATES}/MneApplicationBackend.cpp.in"
                       "${generated}/application_backend_${MNE_APPLICATION_BACKEND}.cpp" @ONLY)
        target_sources(${target} PRIVATE "${generated}/application_backend_${MNE_APPLICATION_BACKEND}.cpp")
        string(APPEND MNE_APPLICATION_BACKEND_DECLARATIONS "mne::viz::ApplicationBackend mne_application_backend_${MNE_APPLICATION_BACKEND}();\n")
        string(APPEND MNE_APPLICATION_BACKEND_ENTRIES "mne_application_backend_${MNE_APPLICATION_BACKEND}(), ")
        string(APPEND MNE_APPLICATION_BACKEND_DECLARATIONS "mne::viz::TrayBackend mne_application_tray_${MNE_APPLICATION_BACKEND}();\n")
        string(APPEND MNE_APPLICATION_TRAY_ENTRIES "mne_application_tray_${MNE_APPLICATION_BACKEND}(), ")
    endforeach()
    list(LENGTH backends MNE_APPLICATION_BACKEND_COUNT)
    configure_file("${_MNE_APPLICATION_TEMPLATES}/MneApplicationBackends.cpp.in" "${generated}/application_backends.cpp" @ONLY)
    target_sources(${target} PRIVATE "${generated}/application_backends.cpp")
    message(STATUS "${target} window backends: ${backends}")

    # A console program, also on Windows: it runs headless too and writes its usage to the console
    set_target_properties(${target} PROPERTIES WIN32_EXECUTABLE FALSE MNE_APPLICATION_BACKENDS "${backends}")
    if(NOT BUILD_SHARED_LIBS)
        target_compile_definitions(${target} PRIVATE STATICBUILD)
    endif()
    if(WIN32 AND APP_WINDOWS_ICON)
        file(TO_CMAKE_PATH "${APP_WINDOWS_ICON}" ico)
        file(WRITE "${generated}/${target}_icon.rc" "IDI_ICON1 ICON \"${ico}\"\n")
        target_sources(${target} PRIVATE "${generated}/${target}_icon.rc")
    endif()

    # In the browser: the page of the application, drawn by the SDL backend into its canvas (D51)
    if(WASM)
        set(title "${APP_BUNDLE_NAME}")
        if(NOT title)
            set(title ${target})
        endif()
        mne_add_browser_page(${target} TITLE "${title}" ICON "${APP_BROWSER_ICON}" RESOURCES ${APP_BROWSER_RESOURCES})
    endif()

    # With a window backend (Qt or SDL) the application is the app bundle <target>.app on macOS, so the Dock and the
    # application switcher show its name and icon; bin/<target> links to its executable, so the command line and the
    # tests find it beside the other programs
    set(bundle OFF)
    if(APPLE AND BUILD_MAC_APP_BUNDLE AND backends AND APP_BUNDLE_NAME AND APP_BUNDLE_IDENTIFIER)
        set(bundle ON)
    endif()
    if(bundle)
        set(MNE_APPLICATION_MINIMUM_MACOS ${CMAKE_OSX_DEPLOYMENT_TARGET})
        if(NOT MNE_APPLICATION_MINIMUM_MACOS)
            set(MNE_APPLICATION_MINIMUM_MACOS 12.0)
        endif()
        set(MACOSX_BUNDLE_EXECUTABLE_NAME ${target})
        set(MACOSX_BUNDLE_BUNDLE_NAME "${APP_BUNDLE_NAME}")
        set(MACOSX_BUNDLE_GUI_IDENTIFIER ${APP_BUNDLE_IDENTIFIER})
        set(MACOSX_BUNDLE_SHORT_VERSION_STRING ${MNE_CPP_VERSION})
        set(MACOSX_BUNDLE_BUNDLE_VERSION ${MNE_CPP_VERSION})
        set(MACOSX_BUNDLE_COPYRIGHT "Copyright (c) MNE-CPP Authors. BSD-3-Clause.")
        set(MACOSX_BUNDLE_ICON_FILE "")
        # The files the bundle opens on a double click in Finder, as their default viewer
        set(MNE_APPLICATION_DOCUMENT_TYPES "")
        if(APP_DOCUMENT_NAME AND APP_DOCUMENT_EXTENSIONS)
            set(extensions "")
            foreach(extension IN LISTS APP_DOCUMENT_EXTENSIONS)
                string(APPEND extensions "                <string>${extension}</string>\n")
            endforeach()
            set(MNE_APPLICATION_DOCUMENT_TYPES "    <key>CFBundleDocumentTypes</key>\n    <array>\n        <dict>\n            <key>CFBundleTypeName</key>\n            <string>${APP_DOCUMENT_NAME}</string>\n            <key>CFBundleTypeRole</key>\n            <string>Viewer</string>\n            <key>LSHandlerRank</key>\n            <string>Default</string>\n            <key>CFBundleTypeExtensions</key>\n            <array>\n${extensions}            </array>\n        </dict>\n    </array>\n")
        endif()
        if(APP_MACOS_ICON)
            get_filename_component(MACOSX_BUNDLE_ICON_FILE "${APP_MACOS_ICON}" NAME)
            target_sources(${target} PRIVATE "${APP_MACOS_ICON}")
            set_source_files_properties("${APP_MACOS_ICON}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
        endif()
        # The icon macOS 26 and later draw themselves: the Icon Composer document compiled into Assets.car. actool
        # also writes an .icns of it, which stays in the build folder: the bundle keeps MACOS_ICON for macOS 14 and 15
        set(MNE_APPLICATION_ICON_NAME "")
        if(APP_MACOS_LAYERED_ICON)
            _mne_find_actool()
        endif()
        if(APP_MACOS_LAYERED_ICON AND MNE_ACTOOL)
            get_filename_component(icon_name "${APP_MACOS_LAYERED_ICON}" NAME_WE)
            file(GLOB_RECURSE icon_files CONFIGURE_DEPENDS "${APP_MACOS_LAYERED_ICON}/*")
            set(compiled "${generated}/icon")
            add_custom_command(OUTPUT "${compiled}/Assets.car"
                COMMAND ${CMAKE_COMMAND} -E rm -rf "${compiled}"
                COMMAND ${CMAKE_COMMAND} -E make_directory "${compiled}"
                COMMAND "${MNE_ACTOOL}" "${APP_MACOS_LAYERED_ICON}" --compile "${compiled}" --platform macosx
                        --minimum-deployment-target ${MNE_APPLICATION_MINIMUM_MACOS} --app-icon ${icon_name}
                        --output-partial-info-plist "${compiled}/Info.plist" --errors --warnings --output-format human-readable-text
                DEPENDS ${icon_files}
                COMMENT "Compiling the macOS icon ${icon_name}.icon of ${target}"
                VERBATIM)
            target_sources(${target} PRIVATE "${compiled}/Assets.car")
            set_source_files_properties("${compiled}/Assets.car" PROPERTIES GENERATED TRUE MACOSX_PACKAGE_LOCATION Resources)
            set(MNE_APPLICATION_ICON_NAME "    <key>CFBundleIconName</key>\n    <string>${icon_name}</string>\n")
        endif()
        configure_file("${_MNE_APPLICATION_TEMPLATES}/MneApplicationInfo.plist.in" "${generated}/Info.plist")
        set_target_properties(${target} PROPERTIES
            MACOSX_BUNDLE TRUE
            MACOSX_BUNDLE_INFO_PLIST "${generated}/Info.plist"
            MACOSX_BUNDLE_BUNDLE_NAME "${APP_BUNDLE_NAME}"
            MACOSX_BUNDLE_GUI_IDENTIFIER ${APP_BUNDLE_IDENTIFIER}
            MACOSX_BUNDLE_ICON_FILE "${MACOSX_BUNDLE_ICON_FILE}"
            MACOSX_BUNDLE_SHORT_VERSION_STRING ${MNE_CPP_VERSION}
            MACOSX_BUNDLE_BUNDLE_VERSION ${MNE_CPP_VERSION}
            MACOSX_BUNDLE_COPYRIGHT "${MACOSX_BUNDLE_COPYRIGHT}")
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E create_symlink ${target}.app/Contents/MacOS/${target} $<TARGET_BUNDLE_DIR:${target}>/../${target}
            COMMENT "bin/${target} -> ${target}.app/Contents/MacOS/${target}"
            VERBATIM)
    else()
        set_target_properties(${target} PROPERTIES MACOSX_BUNDLE FALSE)
    endif()

    if(NOT APP_NO_INSTALL)
        if(NOT APP_INSTALL_DESTINATION)
            set(APP_INSTALL_DESTINATION bin)
        endif()
        install(TARGETS ${target}
            BUNDLE DESTINATION ${APP_INSTALL_DESTINATION} COMPONENT applications
            RUNTIME DESTINATION ${APP_INSTALL_DESTINATION} COMPONENT applications
            LIBRARY DESTINATION lib COMPONENT applications)
        if(bundle)
            install(CODE "execute_process(COMMAND \${CMAKE_COMMAND} -E create_symlink ${target}.app/Contents/MacOS/${target} \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${APP_INSTALL_DESTINATION}/${target}\")"
                COMPONENT applications)
        endif()
    endif()
endfunction()

function(mne_embed_resource target)
    cmake_parse_arguments(EMBED "" "FILE;FUNCTION" "" ${ARGN})
    if(NOT EMBED_FILE OR NOT EMBED_FUNCTION)
        message(FATAL_ERROR "mne_embed_resource(${target}): FILE and FUNCTION are needed")
    endif()
    string(REGEX MATCH "^(.*)::([A-Za-z_][A-Za-z0-9_]*)$" _qualified "${EMBED_FUNCTION}")
    if(_qualified)
        set(_namespace "${CMAKE_MATCH_1}")
        set(_name "${CMAKE_MATCH_2}")
    else()
        set(_namespace "")
        set(_name "${EMBED_FUNCTION}")
    endif()
    file(READ "${EMBED_FILE}" _hex HEX)
    string(LENGTH "${_hex}" _length)
    math(EXPR _bytes "${_length} / 2")
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _array "${_hex}")
    # Lines of 24 bytes
    string(REGEX REPLACE "((0x[0-9a-f][0-9a-f],){24})" "\\1\n    " _array "${_array}")
    get_filename_component(_file_name "${EMBED_FILE}" NAME)
    set(_open "")
    set(_close "")
    if(_namespace)
        set(_open "namespace ${_namespace}\n{\n")
        set(_close "} // namespace ${_namespace}\n")
    endif()
    set(_source "${CMAKE_BINARY_DIR}/generated/${target}/${_name}.cpp")
    file(CONFIGURE OUTPUT "${_source}" CONTENT "// Generated by mne_embed_resource() from ${_file_name}; do not edit.\n#include <cstdint>\n#include <span>\n\n${_open}std::span<const std::uint8_t> ${_name}();\n\nstd::span<const std::uint8_t> ${_name}()\n{\n    static constexpr std::uint8_t kBytes[${_bytes}] = {\n    ${_array}};\n    return {kBytes, sizeof(kBytes)};\n}\n${_close}" @ONLY)
    target_sources(${target} PRIVATE "${_source}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${EMBED_FILE}")
endfunction()
