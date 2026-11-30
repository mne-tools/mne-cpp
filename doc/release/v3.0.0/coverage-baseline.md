# MNE-CPP v3.0.0 coverage baseline

Commit: `4e4bef9ad10ee33ccfe778c84d332be8477def8c`
Coverage source: https://github.com/mne-tools/mne-cpp/actions/runs/46365195762

## Totals

- Lines: 119,458 / 145,371 (82.17%)
- Branches: 58,083 / 93,441 (62.16%)
- Files: 1,532
- Codecov model (partials as hits): 118,232 / 145,371 (81.33%)

## Scope

| Scope | Lines | Coverage | Branches | Branch coverage |
|---|---:|---:|---:|---:|
| `src/libs` | 77,527 / 84,346 | 91.92% | 42,293 / 59,972 | 70.52% |
| `src/apps` | 27,744 / 45,653 | 60.77% | 9,192 / 24,216 | 37.96% |
| `src/tools` | 14,187 / 15,372 | 92.29% | 6,598 / 9,253 | 71.31% |

## Exclusions

| Pattern | Reported files | Reported lines | Reason |
|---|---:|---:|---|
| `*_autogen/*` | 277 | 10,222 | Generated in the build tree by Qt AUTOMOC/AUTOUIC/AUTORCC; not maintained source, not in the repository, and not mappable by Codecov. |
| `src/libs/mne/acq/devices/brainamp/brainamp_driver_win32.cpp` | 0 | 0 | Built only on Windows with Brain Products' BrainAmpIoCtl.h; needs the BrainAmp USB/PCI driver and an amplifier. brainamp://?simulate=1 covers the rest of the source. |
| `src/libs/mne/acq/devices/gusbamp/gusbamp_driver_win32.cpp` | 0 | 0 | Built only on Windows; needs the g.USBamp API DLL and amplifiers. gusbamp://?simulate=1 covers the rest of the source. |
| `src/libs/mne/acq/devices/tmsi/tmsi_driver_win32.cpp` | 0 | 0 | Built only on Windows; needs the TMSi SDK DLL and an amplifier. tmsi://?simulate=1 covers the rest of the source. |
| `src/apps/mne_scan/plugins/dummytoolbox/*` | 0 | 0 | Template for plugin authors; no CMakeLists.txt adds its directory, so no target compiles it. |
| `src/apps/mne_analyze/plugins/sampleplugin/*` | 0 | 0 | Template for plugin authors; its add_subdirectory() is commented out in mne_analyze/plugins/CMakeLists.txt. |
| `src/libs/mne/viz/backends/sdl/*` | 0 | 0 | Built only with BUILD_VIZ_SDL=ON, which needs SDL3; the coverage build has no SDL3. The Qt-free CI job builds the SDL backend and runs ex_scene_sdl with the dummy video driver. |
| `src/tools/acquisition/mne_acq/acq_view_sdl.cpp` | 0 | 0 | The SDL window of mne_acq view, built only with mne_viz_sdl (BUILD_VIZ_SDL=ON, SDL3); the coverage build has no SDL3 and builds acq_view_qt.cpp instead. The Qt-free CI job builds it. |
| `src/tools/visualization/mne_screenshot_regression/brain_render_unavailable.cpp` | 0 | 0 | Built only without mne_viz_qt (MNE_BUILD_QT=OFF), where it reports that rendering is unavailable; the coverage build has Qt and builds brain_render_qt.cpp instead. The Qt-free CI job builds it and test_tool_smoke runs the tool. |

## Completeness

896 of 912 tracked translation units are in the report and 12 are excluded. 4 contain no executable code; 0 are missing; 0 reported files are untracked.
- no executable code: `src/libs/mne/inv/dipole_fit/inv_dipole_forward.cpp`
- no executable code: `src/libs/mne/inv/minimum_norm/inv_cmne_settings.cpp`
- no executable code: `src/libs/mne/mne/mne_msh_eyes.cpp`
- no executable code: `src/libs/mne/mne/mne_msh_light_set.cpp`

## Priority files

| Uncovered lines | Covered / found | File |
|---:|---:|---|
| 3,612 | 2,606 / 6,218 | `src/apps/mne_analyze_studio/workbench/mainwindow.cpp` |
| 834 | 1,872 / 2,706 | `src/apps/mne_browse/Windows/mainwindow.cpp` |
| 666 | 1,545 / 2,211 | `src/apps/mne_inspect/app/mainwindow.cpp` |
| 628 | 499 / 1,127 | `src/apps/mne_analyze/plugins/cortical_surface/cortical_surface.cpp` |
| 397 | 614 / 1,011 | `src/apps/mne_browse/Windows/datawindow.cpp` |
| 371 | 258 / 629 | `src/apps/mne_browse/Models/rawmodel.cpp` |
| 369 | 648 / 1,017 | `src/apps/mne_browse/Models/annotationmodel.cpp` |
| 345 | 287 / 632 | `src/apps/mne_analyze_studio/extensions/fiff_browser_extension/browsercore/Models/rawmodel.cpp` |
| 333 | 1,558 / 1,891 | `src/libs/mne/viz/backends/qt/3d/view/brainviewcore.cpp` |
| 312 | 54 / 366 | `src/apps/mne_scan/plugins/hpi/hpi.cpp` |
| 301 | 369 / 670 | `src/apps/mne_align/align_wizard.cpp` |
| 281 | 307 / 588 | `src/apps/mne_scan/mne_scan/mainwindow.cpp` |
| 223 | 94 / 317 | `src/apps/mne_scan/plugins/rtfwd/rtfwd.cpp` |
| 217 | 156 / 373 | `src/apps/mne_scan/plugins/writetofile/writetofile.cpp` |
| 213 | 163 / 376 | `src/apps/mne_align/mne_align.cpp` |
| 204 | 177 / 381 | `src/apps/mne_analyze/libs/anShared/Model/eventmodel.cpp` |
| 202 | 80 / 282 | `src/apps/mne_analyze_studio/extensions/fiff_browser_extension/browsercore/Models/eventmodel.cpp` |
| 195 | 132 / 327 | `src/apps/mne_align/align_3d_view.cpp` |
| 194 | 18 / 212 | `src/apps/mne_scan/libs/scDisp/realtimemultisamplearraywidget.cpp` |
| 183 | 50 / 233 | `src/apps/mne_scan/libs/scDisp/realtimeevokedsetwidget.cpp` |
| 172 | 169 / 341 | `src/apps/mne_analyze_studio/extensions/analysis_results_extension/analysisresultswidget.cpp` |
| 171 | 438 / 609 | `src/apps/mne_browse/Windows/averagewindow.cpp` |
| 155 | 1,636 / 1,791 | `src/libs/mne/fwd/fwd_bem_model.cpp` |
| 153 | 53 / 206 | `src/apps/mne_analyze/libs/events/eventsharedmemmanager.cpp` |
| 152 | 324 / 476 | `src/apps/mne_analyze_studio/workbench/llmsettingsdialog.cpp` |
