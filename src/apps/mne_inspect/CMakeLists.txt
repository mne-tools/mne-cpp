# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# MNE Inspect 3.0 (D62, T27.1): the quick viewer beside MNE Analyze, a profile of MNE Analyze's core and views on the
# shared application frame - its name, gold icon and accent, a read-only registry, the viewer's window and the
# hand-over to MNE Analyze and MNE Browse (mne_inspect_profile, no Qt and no SDL) - and the mne_inspect executable.
cmake_minimum_required(VERSION 3.14)
project(mne_inspect LANGUAGES CXX)

# The library (T27.2): a folder or BIDS dataset listed with its metadata, filters, flags and ratings in its sidecar,
# previews drawn on threads of their own and cached, and the inspect.library.* commands (no Qt and no SDL)
add_library(mne_inspect_library STATIC
    inspect_library.cpp inspect_library.h
    inspect_library_commands.cpp inspect_library_commands.h
    inspect_previews.cpp inspect_previews.h)
target_include_directories(mne_inspect_library PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(mne_inspect_library PUBLIC mne_analyze_core mne_viz mne_engine mne_inv mne_dsp mne_fs mne_mri mne_io mne_core mne_base)
set_target_properties(mne_inspect_library PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(mne_inspect_library PUBLIC STATICBUILD)
endif()

add_library(mne_inspect_profile STATIC inspect_profile.cpp inspect_profile.h inspect_library_view.cpp inspect_library_view.h)
target_include_directories(mne_inspect_profile PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(mne_inspect_profile PUBLIC mne_inspect_library mne_analyze_app mne_analyze_core mne_viz mne_engine mne_base)
# The "In" icon of 2.x in gold, compiled in: the brand mark of the window needs no resource file
mne_embed_resource(mne_inspect_profile FILE ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons/icon_mne_inspect_256x256.png
                   FUNCTION mne::inspect_icon_png)
set_target_properties(mne_inspect_profile PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(mne_inspect_profile PUBLIC STATICBUILD)
endif()

# With Qt on macOS the bundle mne_inspect.app, bin/mne_inspect links to its executable; it is the default viewer of the
# files MNE reads (the installers register them on Windows and Linux)
mne_add_application(${PROJECT_NAME}
    SOURCES main.cpp
    WINDOWS_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons/icon_mne_inspect.ico
    MACOS_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons/mne_inspect.icns
    MACOS_LAYERED_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons/mne_inspect.icon
    BUNDLE_NAME "MNE Inspect"
    BUNDLE_IDENTIFIER org.mne-cpp.mne-inspect
    DOCUMENT_NAME "MEG, EEG and MRI files"
    DOCUMENT_EXTENSIONS fif stc mgz mgh dip bdip mna
    BROWSER_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/appIcons/icon_mne_inspect_1024x1024.png
    BROWSER_RESOURCES general/coilDefinitions general/sensorSurfaces general/selectionGroups general/2DLayouts)
target_link_libraries(${PROJECT_NAME} PRIVATE mne_inspect_profile)
