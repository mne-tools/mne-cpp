# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# MNE Anonymize 3.0 (TASK 22): the Qt-free core shared with the command-line tool mne_anonymize, and the window
# mne_anonymize_gui drawn by mne_viz on the shared application frame, also without Qt
add_subdirectory(core)
if(BUILD_MNE_ANONYMIZE_GUI)
    add_subdirectory(ui)
    add_subdirectory(app)
endif()
