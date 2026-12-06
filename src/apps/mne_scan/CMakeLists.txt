# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2022-2026 MNE-CPP Authors
#   Gabriel Motta <gabrielbenmotta@gmail.com>
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

option(NO_MNE_SCAN_PLUGINS "Skip building MNE Scan plugins." OFF)

# MNE Scan 3.0 (D37): the Qt-free core and the mne_scan executable, also without Qt
add_subdirectory(core)
add_subdirectory(ui)
add_subdirectory(app)
if(BUILD_VIZ_SDL AND TARGET mne_viz_sdl)
    add_subdirectory(sdl)
endif()

# MNE Scan 2.x, as mne_scan2 with its libraries and plugins, until they are retired (T4.6)
if(MNE_BUILD_QT)
    add_subdirectory(mne_scan)
    add_subdirectory(libs)

    if(NOT NO_MNE_SCAN_PLUGINS)
        add_subdirectory(plugins)
    endif()
endif()
