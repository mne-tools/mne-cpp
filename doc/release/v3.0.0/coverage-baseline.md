# MNE-CPP v3.0.0 coverage baseline

Commit: `89ad82849c2dda4113ac222f89a512d00dffe062`
Coverage source: https://github.com/chdinh/mne-cpp/actions/runs/50243551682

## Totals

- Lines: 161,045 / 174,271 (92.41%)
- Branches: 92,878 / 132,383 (70.16%)
- Files: 1,314
- Codecov model (partials as hits): 159,264 / 174,271 (91.39%)

## Scope

| Scope | Lines | Coverage | Branches | Branch coverage |
|---|---:|---:|---:|---:|
| `src/libs` | 113,785 / 122,297 | 93.04% | 67,269 / 93,422 | 72.01% |
| `src/apps` | 29,638 / 33,013 | 89.78% | 16,516 / 26,257 | 62.90% |
| `src/tools` | 17,622 / 18,961 | 92.94% | 9,093 / 12,704 | 71.58% |

## Exclusions

| Pattern | Reported files | Reported lines | Reason |
|---|---:|---:|---|
| `*_autogen/*` | 2 | 32 | Generated in the build tree by Qt AUTOMOC/AUTOUIC/AUTORCC; not maintained source, not in the repository, and not mappable by Codecov. |
| `src/libs/mne/acq/devices/brainamp/brainamp_driver_win32.cpp` | 0 | 0 | Built only on Windows with Brain Products' BrainAmpIoCtl.h; needs the BrainAmp USB/PCI driver and an amplifier. brainamp://?simulate=1 covers the rest of the source. |
| `src/libs/mne/acq/devices/gusbamp/gusbamp_driver_win32.cpp` | 0 | 0 | Built only on Windows; needs the g.USBamp API DLL and amplifiers. gusbamp://?simulate=1 covers the rest of the source. |
| `src/libs/mne/acq/devices/tmsi/tmsi_driver_win32.cpp` | 0 | 0 | Built only on Windows; needs the TMSi SDK DLL and an amplifier. tmsi://?simulate=1 covers the rest of the source. |
| `src/libs/mne/viz/backends/sdl/*` | 0 | 0 | Built only with BUILD_VIZ_SDL=ON, which needs SDL3; the coverage build has no SDL3. The Qt-free CI job builds the SDL backend and runs ex_viz_sdl with the dummy video driver. |
| `src/tools/acquisition/mne_acq/acq_view_sdl.cpp` | 0 | 0 | The SDL window of mne_acq view, built only with mne_viz_sdl (BUILD_VIZ_SDL=ON, SDL3); the coverage build has no SDL3 and builds acq_view_qt.cpp instead. The Qt-free CI job builds it. |

## Completeness

774 of 786 tracked translation units are in the report and 10 are excluded. 2 contain no executable code; 0 are missing; 0 reported files are untracked.
- no executable code: `src/libs/mne/inv/dipole_fit/dipole_forward.cpp`
- no executable code: `src/libs/mne/inv/minimum_norm/cmne_settings.cpp`

## Priority files

| Uncovered lines | Covered / found | File |
|---:|---:|---|
| 285 | 1,145 / 1,430 | `src/apps/mne_browse/ui/browse_commands.cpp` |
| 206 | 1,079 / 1,285 | `src/apps/mne_scan/ui/scan_window.cpp` |
| 191 | 1,711 / 1,902 | `src/libs/mne/viz/brain/brain_scene_view.cpp` |
| 185 | 1,688 / 1,873 | `src/apps/mne_scan/core/scan_session.cpp` |
| 171 | 1,098 / 1,269 | `src/apps/mne_analyze/app/analyze_views.cpp` |
| 166 | 1,191 / 1,357 | `src/libs/mne/viz/workbench/tile_workspace.cpp` |
| 161 | 757 / 918 | `src/apps/mne_browse/ui/browse_window.cpp` |
| 159 | 1,686 / 1,845 | `src/libs/mne/fwd/bem/conductor_model.cpp` |
| 151 | 726 / 877 | `src/apps/mne_scan/ui/scan_window_views.cpp` |
| 143 | 1,499 / 1,642 | `src/apps/mne_analyze/app/analyze_window.cpp` |
| 143 | 1,959 / 2,102 | `src/libs/mne/viz/workbench/workbench_shell.cpp` |
| 136 | 626 / 762 | `src/apps/mne_analyze/core/analyze_commands.cpp` |
| 127 | 734 / 861 | `src/apps/mne_scan/ui/scan_signal_views.cpp` |
| 127 | 1,301 / 1,428 | `src/libs/mne/fwd/source_space/source_space.cpp` |
| 114 | 490 / 604 | `src/apps/mne_analyze/app/analyze_brain_scene.cpp` |
| 114 | 1,086 / 1,200 | `src/libs/mne/engine/launcher/launcher.cpp` |
| 112 | 1,138 / 1,250 | `src/libs/mne/viz/panels/form_view.cpp` |
| 107 | 1,110 / 1,217 | `src/apps/mne_analyze/core/analyze_session.cpp` |
| 100 | 885 / 985 | `src/apps/mne_analyze/core/analyze_file_content.cpp` |
| 99 | 801 / 900 | `src/libs/mne/viz/app/application.cpp` |
| 97 | 582 / 679 | `src/apps/mne_analyze/core/analyze_coreg.cpp` |
| 96 | 485 / 581 | `src/apps/mne_launcher/ui/launcher_catalog_figure.cpp` |
| 96 | 926 / 1,022 | `src/apps/mne_scan/ui/scan_modality_views.cpp` |
| 94 | 496 / 590 | `src/libs/mne/io/bids/bids_raw_data.cpp` |
| 90 | 1,029 / 1,119 | `src/libs/mne/viz/host/trace_browser_client.cpp` |
