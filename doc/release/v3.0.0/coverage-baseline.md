# MNE-CPP v3.0.0 coverage baseline

Commit: `a29ae40e3d92cd08d08623d1814e945cd31a8d7d`
Coverage source: https://github.com/chdinh/mne-cpp/actions/runs/50949515030

## Totals

- Lines: 175,828 / 189,948 (92.57%)
- Branches: 104,070 / 147,487 (70.56%)
- Files: 1,352
- Codecov model (partials as hits): 173,869 / 189,948 (91.54%)

## Scope

| Scope | Lines | Coverage | Branches | Branch coverage |
|---|---:|---:|---:|---:|
| `src/libs` | 123,087 / 132,130 | 93.16% | 73,884 / 102,499 | 72.08% |
| `src/apps` | 35,108 / 38,854 | 90.36% | 21,063 / 32,262 | 65.29% |
| `src/tools` | 17,633 / 18,964 | 92.98% | 9,123 / 12,726 | 71.69% |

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

793 of 806 tracked translation units are in the report and 11 are excluded. 2 contain no executable code; 0 are missing; 0 reported files are untracked.
- no executable code: `src/libs/mne/inv/dipole_fit/dipole_forward.cpp`
- no executable code: `src/libs/mne/inv/minimum_norm/cmne_settings.cpp`

## Priority files

| Uncovered lines | Covered / found | File |
|---:|---:|---|
| 381 | 2,724 / 3,105 | `src/libs/mne/viz/workbench/workbench_shell.cpp` |
| 279 | 1,275 / 1,554 | `src/apps/mne_browse/ui/browse_commands.cpp` |
| 273 | 1,018 / 1,291 | `src/apps/mne_analyze/app/analyze_views.cpp` |
| 259 | 1,310 / 1,569 | `src/apps/mne_scan/ui/scan_window.cpp` |
| 201 | 2,339 / 2,540 | `src/apps/mne_scan/core/scan_session.cpp` |
| 199 | 1,468 / 1,667 | `src/libs/mne/viz/workbench/tile_workspace.cpp` |
| 194 | 1,669 / 1,863 | `src/apps/mne_analyze/app/analyze_window.cpp` |
| 189 | 1,358 / 1,547 | `src/libs/mne/viz/app/window_endpoint.cpp` |
| 181 | 1,721 / 1,902 | `src/libs/mne/viz/brain/brain_scene_view.cpp` |
| 172 | 919 / 1,091 | `src/apps/mne_browse/ui/browse_window.cpp` |
| 157 | 1,704 / 1,861 | `src/libs/mne/fwd/bem/conductor_model.cpp` |
| 146 | 748 / 894 | `src/apps/mne_scan/ui/scan_window_views.cpp` |
| 132 | 668 / 800 | `src/apps/mne_analyze/core/analyze_commands.cpp` |
| 128 | 1,256 / 1,384 | `src/apps/mne_analyze/core/analyze_session.cpp` |
| 127 | 1,301 / 1,428 | `src/libs/mne/fwd/source_space/source_space.cpp` |
| 126 | 954 / 1,080 | `src/libs/mne/viz/app/application.cpp` |
| 122 | 748 / 870 | `src/apps/mne_scan/ui/scan_signal_views.cpp` |
| 122 | 1,142 / 1,264 | `src/libs/mne/engine/launcher/launcher.cpp` |
| 121 | 574 / 695 | `src/libs/mne/viz/host/trace_browser_tools.cpp` |
| 114 | 992 / 1,106 | `src/apps/mne_analyze/core/analyze_file_content.cpp` |
| 114 | 1,207 / 1,321 | `src/libs/mne/viz/panels/form_view.cpp` |
| 106 | 625 / 731 | `src/apps/mne_analyze/app/analyze_brain_scene.cpp` |
| 102 | 519 / 621 | `src/apps/mne_launcher/ui/launcher_catalog_figure.cpp` |
| 96 | 926 / 1,022 | `src/apps/mne_scan/ui/scan_modality_views.cpp` |
| 94 | 496 / 590 | `src/libs/mne/io/bids/bids_raw_data.cpp` |
