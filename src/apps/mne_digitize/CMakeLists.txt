# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# MNE Digitize 3.0 (TASK 25, D59): live head digitization on the shared application frame - the Qt-free core (the
# digitization with its digitizer and the digitize.* commands, which MNE Scan's Digitize step shares), the
# toolkit-free window and the mne_digitize executable, also without Qt
add_subdirectory(core)
add_subdirectory(ui)
if(BUILD_MNE_DIGITIZE)
  add_subdirectory(app)
endif()
