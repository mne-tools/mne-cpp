# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2022-2026 MNE-CPP Authors
#   Gabriel Motta <gabrielbenmotta@gmail.com>
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# MNE Scan 3.0 (D37): the Qt-free core and the mne_scan executable, also without Qt
add_subdirectory(core)
add_subdirectory(ui)
add_subdirectory(app)
if(BUILD_VIZ_SDL AND TARGET mne_viz_sdl)
    add_subdirectory(sdl)
endif()
