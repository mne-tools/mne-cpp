# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# MNE Launcher's window and background process (TASK 28, D63): the Qt-free core (catalog, session, environment, the
# background process), the toolkit-free window and the program mne_launcher_gui on the shared application frame with
# the SDL backend only. mne_launcher, the launcher without a window, is a command-line tool (src/tools/installation).
add_subdirectory(core)
add_subdirectory(ui)
if(BUILD_MNE_LAUNCHER_WINDOW)
    add_subdirectory(app)
endif()
