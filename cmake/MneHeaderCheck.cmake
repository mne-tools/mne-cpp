# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#[=======================================================================[.rst:
MneHeaderCheck
--------------

``mne_add_header_check(<directory>)`` adds, for every library defined in
``<directory>`` or below that has an access header ``<mne/<lib>/<lib>.h>``, an
object library ``<library>_header_check`` that compiles one generated
translation unit per public header and one for the access header, each holding
only ``#include <that header>`` (T11.3). The public headers are the ones the
access header includes, which ``scripts/quality/check_headers.py`` keeps equal
to the headers the library installs. A header that relies on an include it
does not write fails to compile. The translation units link the library as a
consumer of the SDK does: with the Qt modules and Eigen that the library and
the MNE-CPP libraries below it link, which the SDK's package configuration adds
to the imported targets. They use no precompiled header, so nothing hides a
missing include. ``mne_header_check`` builds all of them.

Controlled by ``MNE_HEADER_CHECK`` (OFF by default; one CI job turns it on).
Requires that ``mne_precompile_headers(<directory>)`` registered the access
headers first.
#]=======================================================================]

include_guard(GLOBAL)

option(MNE_HEADER_CHECK "Compile every public header and every access header of the libraries on its own" OFF)

# The Qt modules and Eigen that <library> and the MNE-CPP libraries it links (recursively) link.
function(_mne_header_check_deps library out)
    set(pending ${library})
    set(seen)
    set(deps)
    while(pending)
        list(POP_FRONT pending current)
        if(current IN_LIST seen OR NOT TARGET ${current})
            continue()
        endif()
        list(APPEND seen ${current})
        get_target_property(links ${current} LINK_LIBRARIES)
        get_target_property(interface ${current} INTERFACE_LINK_LIBRARIES)
        foreach(link IN LISTS links interface)
            if(link MATCHES "^(Eigen3::Eigen|Qt[56]::[A-Za-z0-9]+)$")
                list(APPEND deps ${link})
            elseif(link MATCHES "^mne_")
                list(APPEND pending ${link})
            endif()
        endforeach()
    endwhile()
    list(REMOVE_DUPLICATES deps)
    set(${out} ${deps} PARENT_SCOPE)
endfunction()

function(mne_add_header_check directory)
    if(NOT MNE_HEADER_CHECK)
        return()
    endif()
    _mne_pch_targets("${directory}" targets)
    set(checks)
    foreach(library IN LISTS targets)
        get_property(access GLOBAL PROPERTY MNE_ACCESS_HEADER_${library})
        if(NOT access)
            continue()
        endif()
        string(REGEX REPLACE "^<(.*)>$" "\\1" access "${access}")
        get_filename_component(access_dir "${access}" DIRECTORY)
        get_target_property(source_dir ${library} SOURCE_DIR)
        get_filename_component(access_name "${access}" NAME)
        file(STRINGS "${source_dir}/${access_name}" lines REGEX "^#include \"[^\"]+\"")
        set(headers "${access}")
        foreach(line IN LISTS lines)
            string(REGEX REPLACE "^#include \"([^\"]+)\".*$" "\\1" header "${line}")
            list(APPEND headers "${access_dir}/${header}")
        endforeach()

        set(sources)
        foreach(header IN LISTS headers)
            string(REGEX REPLACE "[/.]" "_" stem "${header}")
            set(source "${CMAKE_BINARY_DIR}/header_check/${library}/${stem}.cpp")
            file(GENERATE OUTPUT "${source}" CONTENT "#include <${header}>\n")
            list(APPEND sources "${source}")
        endforeach()

        add_library(${library}_header_check OBJECT ${sources})
        _mne_header_check_deps(${library} deps)
        target_link_libraries(${library}_header_check PRIVATE ${library} ${deps})
        set_target_properties(${library}_header_check PROPERTIES DISABLE_PRECOMPILE_HEADERS ON AUTOMOC OFF)
        list(APPEND checks ${library}_header_check)
    endforeach()
    add_custom_target(mne_header_check DEPENDS ${checks})
endfunction()
