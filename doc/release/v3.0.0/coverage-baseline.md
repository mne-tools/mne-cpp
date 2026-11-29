# MNE-CPP v3.0.0 coverage baseline

Commit: `3e9e14a165557b9ebd90db097e4f91d5cd531424`
Coverage source: https://github.com/mne-tools/mne-cpp/actions/runs/46225758279

## Totals

- Lines: 114,546 / 144,299 (79.38%)
- Branches: 55,310 / 92,330 (59.90%)
- Files: 1,523
- Codecov model (partials as hits): 113,351 / 144,299 (78.55%)

## Scope

| Scope | Lines | Coverage | Branches | Branch coverage |
|---|---:|---:|---:|---:|
| `src/libs` | 77,407 / 84,306 | 91.82% | 42,091 / 59,912 | 70.25% |
| `src/apps` | 27,612 / 45,640 | 60.50% | 9,177 / 24,208 | 37.91% |
| `src/tools` | 9,527 / 14,353 | 66.38% | 4,042 / 8,210 | 49.23% |

## Exclusions

| Pattern | Reported files | Reported lines | Reason |
|---|---:|---:|---|
| `*_autogen/*` | 277 | 10,208 | Generated in the build tree by Qt AUTOMOC/AUTOUIC/AUTORCC; not maintained source, not in the repository, and not mappable by Codecov. |
| `src/libs/mne/acq/devices/brainamp/brainamp_driver_win32.cpp` | 0 | 0 | Built only on Windows with Brain Products' BrainAmpIoCtl.h; needs the BrainAmp USB/PCI driver and an amplifier. brainamp://?simulate=1 covers the rest of the source. |
| `src/libs/mne/acq/devices/gusbamp/gusbamp_driver_win32.cpp` | 0 | 0 | Built only on Windows; needs the g.USBamp API DLL and amplifiers. gusbamp://?simulate=1 covers the rest of the source. |
| `src/libs/mne/acq/devices/tmsi/tmsi_driver_win32.cpp` | 0 | 0 | Built only on Windows; needs the TMSi SDK DLL and an amplifier. tmsi://?simulate=1 covers the rest of the source. |
| `src/apps/mne_scan/plugins/dummytoolbox/*` | 0 | 0 | Template for plugin authors; no CMakeLists.txt adds its directory, so no target compiles it. |
| `src/apps/mne_analyze/plugins/sampleplugin/*` | 0 | 0 | Template for plugin authors; its add_subdirectory() is commented out in mne_analyze/plugins/CMakeLists.txt. |
| `src/libs/mne/viz/backends/sdl/*` | 0 | 0 | Built only with BUILD_VIZ_SDL=ON, which needs SDL3; the coverage build has no SDL3. The Qt-free CI job builds the SDL backend and runs ex_scene_sdl with the dummy video driver. |

## Completeness

891 of 905 tracked translation units are in the report and 10 are excluded. 4 contain no executable code; 0 are missing; 0 reported files are untracked.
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
| 490 | 13 / 503 | `src/tools/acquisition/mne_acq_bench/main.cpp` |
| 397 | 614 / 1,011 | `src/apps/mne_browse/Windows/datawindow.cpp` |
| 371 | 258 / 629 | `src/apps/mne_browse/Models/rawmodel.cpp` |
| 369 | 648 / 1,017 | `src/apps/mne_browse/Models/annotationmodel.cpp` |
| 345 | 287 / 632 | `src/apps/mne_analyze_studio/extensions/fiff_browser_extension/browsercore/Models/rawmodel.cpp` |
| 344 | 1,547 / 1,891 | `src/libs/mne/viz/backends/qt/3d/view/brainviewcore.cpp` |
| 312 | 54 / 366 | `src/apps/mne_scan/plugins/hpi/hpi.cpp` |
| 301 | 369 / 670 | `src/apps/mne_align/align_wizard.cpp` |
| 281 | 307 / 588 | `src/apps/mne_scan/mne_scan/mainwindow.cpp` |
| 243 | 302 / 545 | `src/tools/inverse/mne_compute_mne/main.cpp` |
| 223 | 94 / 317 | `src/apps/mne_scan/plugins/rtfwd/rtfwd.cpp` |
| 217 | 156 / 373 | `src/apps/mne_scan/plugins/writetofile/writetofile.cpp` |
| 213 | 163 / 376 | `src/apps/mne_align/mne_align.cpp` |
| 207 | 437 / 644 | `src/tools/preprocessing/mne_anonymize/fiffanonymizer.cpp` |
| 204 | 177 / 381 | `src/apps/mne_analyze/libs/anShared/Model/eventmodel.cpp` |
| 202 | 80 / 282 | `src/apps/mne_analyze_studio/extensions/fiff_browser_extension/browsercore/Models/eventmodel.cpp` |
| 195 | 132 / 327 | `src/apps/mne_align/align_3d_view.cpp` |
| 194 | 18 / 212 | `src/apps/mne_scan/libs/scDisp/realtimemultisamplearraywidget.cpp` |
| 185 | 240 / 425 | `src/tools/forward/mne_flash_bem/flashbem.cpp` |
| 183 | 50 / 233 | `src/apps/mne_scan/libs/scDisp/realtimeevokedsetwidget.cpp` |
| 172 | 169 / 341 | `src/apps/mne_analyze_studio/extensions/analysis_results_extension/analysisresultswidget.cpp` |
