# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# The UI effect sweep (scripts/quality/ui_effect_sweep.py) in its short profile: MNE Analyze with the sample data (the
# view's layers, surfaces and colour map and the panel of the Inverse step) and MNE Browse with the sample recording
# (its tiles and side panels), each control changed as a person does. It fails when a control changes nothing visible
# and the window gives no reason, when the wheel moves a section of fixed layout, when a panel scrolls past its
# content, when a hidden tile cannot be brought back by View > Tiles or when two elements share a name. The windows
# run on SDL's dummy video driver; the reports go to the test's build folder.
cmake_minimum_required(VERSION 3.14)
project(test_ui_effect_sweep LANGUAGES NONE)

find_program(MNE_UI_SWEEP_PYTHON NAMES python3 python)
if(NOT MNE_UI_SWEEP_PYTHON)
    add_test(NAME ${PROJECT_NAME} COMMAND "${CMAKE_COMMAND}" -E echo "MNE_TEST_SKIPPED: no Python 3 to run the sweep")
    set_property(TEST ${PROJECT_NAME} PROPERTY SKIP_REGULAR_EXPRESSION "MNE_TEST_SKIPPED:")
    return()
endif()

cmake_path(SET sweep NORMALIZE "${CMAKE_CURRENT_SOURCE_DIR}/../../../scripts/quality/ui_effect_sweep.py")
mne_add_test(${PROJECT_NAME}
    LABELS gui integration
    TIMEOUT 3600
    COMMAND "${MNE_UI_SWEEP_PYTHON}" "${sweep}" --reduced --strict --app analyze --app browse
            --executable "mne_analyze=$<TARGET_FILE:mne_analyze>" --executable "mne_browse=$<TARGET_FILE:mne_browse>"
            --out "${CMAKE_CURRENT_BINARY_DIR}/sweep"
    ENVIRONMENT SDL_VIDEODRIVER=dummy
    REQUIRES_DATA MNE-sample-data/MEG/sample/sample_audvis-ave.fif MNE-sample-data/MEG/sample/sample_audvis_raw.fif
    REQUIRES_TARGETS mne_analyze mne_browse mne_viz_sdl)
