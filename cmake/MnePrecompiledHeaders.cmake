# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#[=======================================================================[.rst:
MnePrecompiledHeaders
---------------------

``mne_precompile_headers(<directory>)`` gives every library target defined in
``<directory>`` or below a precompiled header of the standard library, plus
Eigen and Qt Core for targets that link them. A Qt-free or Eigen-free library
gets neither, so precompiling cannot hide a dependency it does not have.

``mne_precompile_consumer_headers(<directory>)`` does the same for the
executables, plugins and application libraries of the examples, tools and
applications, and adds the access header (``<mne/<lib>/<lib>.h>``) of every
MNE-CPP library a target links directly: consumers include one access header
per library they use (T11.4), so every file of a target parses them once in the
precompiled header instead of once per file. A target with a single C++ source
gains nothing from a precompiled header and gets none.

Controlled by ``MNE_PRECOMPILED_HEADERS``; one CI job builds without them so a
missing ``#include`` still fails somewhere.
#]=======================================================================]

option(MNE_PRECOMPILED_HEADERS
       "Precompile the standard library, Eigen and Qt Core headers of each library, and the access headers of the libraries each multi-file consumer links"
       ON)


function(_mne_pch_targets directory out)
    get_property(targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
    get_property(children DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
    foreach(child IN LISTS children)
        _mne_pch_targets("${child}" child_targets)
        list(APPEND targets ${child_targets})
    endforeach()
    set(${out} ${targets} PARENT_SCOPE)
endfunction()

# The standard library, plus Eigen and Qt Core if the target links them. The lists live here, not in variables of
# the including directory, because the consumers call from other directories.
function(_mne_pch_base_headers target out)
    get_target_property(links ${target} LINK_LIBRARIES)
    set(headers
        <algorithm> <array> <cmath> <cstddef> <cstdint> <cstring> <expected> <filesystem> <format> <functional>
        <map> <memory> <optional> <span> <string> <string_view> <utility> <vector>)
    if(links MATCHES "Eigen3::Eigen")
        list(APPEND headers <Eigen/Core> <Eigen/Dense> <Eigen/SparseCore>)
    endif()
    if(links MATCHES "Qt[56]::Core")
        list(APPEND headers <QByteArray> <QDebug> <QList> <QObject> <QSharedPointer> <QString> <QStringList>)
    endif()
    set(${out} ${headers} PARENT_SCOPE)
endfunction()

function(mne_precompile_headers directory)
    _mne_pch_targets("${directory}" targets)
    # The access header of each library, for the consumers that link it: <mne/viz/backends/qt/viz_qt.h> for mne_viz_qt
    foreach(target IN LISTS targets)
        if(NOT target MATCHES "^mne_(.+)$")
            continue()
        endif()
        set(stem "${CMAKE_MATCH_1}")
        get_target_property(source_dir ${target} SOURCE_DIR)
        file(RELATIVE_PATH relative "${directory}" "${source_dir}")
        if(relative MATCHES "^mne/" AND EXISTS "${source_dir}/${stem}.h")
            set_property(GLOBAL PROPERTY MNE_ACCESS_HEADER_${target} "<${relative}/${stem}.h>")
        endif()
    endforeach()
    if(NOT MNE_PRECOMPILED_HEADERS)
        return()
    endif()
    foreach(target IN LISTS targets)
        get_target_property(type ${target} TYPE)
        if(NOT type MATCHES "^(SHARED|STATIC|MODULE)_LIBRARY$")
            continue()
        endif()
        _mne_pch_base_headers(${target} headers)
        target_precompile_headers(${target} PRIVATE ${headers})
    endforeach()
endfunction()

function(mne_precompile_consumer_headers directory)
    if(NOT MNE_PRECOMPILED_HEADERS)
        return()
    endif()
    _mne_pch_targets("${directory}" targets)
    foreach(target IN LISTS targets)
        get_target_property(type ${target} TYPE)
        if(NOT type MATCHES "^(EXECUTABLE|SHARED_LIBRARY|STATIC_LIBRARY|MODULE_LIBRARY)$")
            continue()
        endif()
        get_target_property(existing ${target} PRECOMPILE_HEADERS)
        get_target_property(reused ${target} PRECOMPILE_HEADERS_REUSE_FROM)
        if(existing OR reused)
            continue()
        endif()
        get_target_property(sources ${target} SOURCES)
        list(FILTER sources INCLUDE REGEX "\\.(cpp|cc|cxx)$")
        list(LENGTH sources source_count)
        if(source_count LESS 2)
            continue()
        endif()
        _mne_pch_base_headers(${target} headers)
        get_target_property(links ${target} LINK_LIBRARIES)
        foreach(library IN LISTS links)
            if(library MATCHES "^mne_")
                get_property(access GLOBAL PROPERTY MNE_ACCESS_HEADER_${library})
                if(access)
                    list(APPEND headers "${access}")
                endif()
            endif()
        endforeach()
        list(REMOVE_DUPLICATES headers)
        target_precompile_headers(${target} PRIVATE ${headers})
    endforeach()
endfunction()
