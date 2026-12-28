# MNE-CPP v3.0.0 coverage baseline

Commit: `c321ea77a76dac24959955ff47f8e081e6bbba77`
Coverage source: https://github.com/chdinh/mne-cpp/actions/runs/52242053008

## Totals

- Lines: 183,330 / 197,134 (93.00%)
- Branches: 119,099 / 174,129 (68.40%)
- Files: 1,392
- Codecov model (partials as hits): 181,620 / 197,134 (92.13%)

## Scope

| Scope | Lines | Coverage | Branches | Branch coverage |
|---|---:|---:|---:|---:|
| `src/libs` | 126,970 / 135,793 | 93.50% | 82,899 / 118,532 | 69.94% |
| `src/apps` | 37,853 / 41,705 | 90.76% | 25,502 / 40,305 | 63.27% |
| `src/tools` | 18,507 / 19,636 | 94.25% | 10,698 / 15,292 | 69.96% |

## Exclusions

| Pattern | Reported files | Reported lines | Reason |
|---|---:|---:|---|
| `*_autogen/*` | 2 | 32 | Generated in the build tree by Qt AUTOMOC/AUTOUIC/AUTORCC; not maintained source, not in the repository, and not mappable by Codecov. |
| `src/libs/mne/acq/devices/brainamp/brainamp_driver_win32.cpp` | 0 | 0 | Built only on Windows with Brain Products' BrainAmpIoCtl.h; needs the BrainAmp USB/PCI driver and an amplifier. brainamp://?simulate=1 covers the rest of the source. |
| `src/libs/mne/acq/devices/gusbamp/gusbamp_driver_win32.cpp` | 0 | 0 | The Windows SDL job measures this native binding's missing-SDK path separately. Linux tests the transfer protocol with scripted I/O; physical acquisition requires the vendor DLL and an amplifier. |
| `src/libs/mne/acq/devices/tmsi/tmsi_driver_win32.cpp` | 0 | 0 | The Windows SDL job measures this native binding's missing-SDK path separately. Linux tests the frame and mode protocol with scripted I/O; physical acquisition requires the vendor DLL and an amplifier. |
| `src/libs/mne/viz/backends/sdl/*` | 0 | 0 | Not built in the Qt-only G2 job. The Linux SDL job measures the backend and C++ browser bridge; macOS adds Metal and AppKit coverage to Codecov. |
| `src/tools/acquisition/mne_acq/acq_view_sdl.cpp` | 0 | 0 | The Qt-only G2 job builds acq_view_qt.cpp instead. The Linux SDL job runs mne_acq view on synthetic data and uploads its SDL implementation to Codecov. |

## Completeness

817 of 830 tracked translation units are in the report and 11 are excluded. 2 contain no executable code; 0 are missing; 0 reported files are untracked.
- no executable code: `src/libs/mne/inv/dipole_fit/dipole_forward.cpp`
- no executable code: `src/libs/mne/inv/minimum_norm/cmne_settings.cpp`

## Priority files

| Uncovered lines | Covered / found | File |
|---:|---:|---|
| 281 | 1,676 / 1,957 | `src/apps/mne_browse/ui/browse_commands.cpp` |
| 271 | 1,022 / 1,293 | `src/apps/mne_analyze/app/analyze_views.cpp` |
| 237 | 1,344 / 1,581 | `src/apps/mne_scan/ui/scan_window.cpp` |
| 219 | 2,883 / 3,102 | `src/libs/mne/viz/workbench/workbench_shell.cpp` |
| 216 | 2,441 / 2,657 | `src/apps/mne_scan/core/scan_session.cpp` |
| 203 | 1,792 / 1,995 | `src/apps/mne_analyze/app/analyze_window.cpp` |
| 186 | 1,323 / 1,509 | `src/libs/mne/viz/app/window_endpoint.cpp` |
| 178 | 1,728 / 1,906 | `src/libs/mne/viz/brain/brain_scene_view.cpp` |
| 162 | 1,485 / 1,647 | `src/libs/mne/viz/workbench/tile_workspace.cpp` |
| 160 | 741 / 901 | `src/apps/mne_scan/ui/scan_window_views.cpp` |
| 158 | 1,705 / 1,863 | `src/libs/mne/fwd/bem/conductor_model.cpp` |
| 135 | 1,121 / 1,256 | `src/apps/mne_browse/ui/browse_window.cpp` |
| 132 | 655 / 787 | `src/apps/mne_analyze/core/analyze_commands.cpp` |
| 131 | 1,269 / 1,400 | `src/libs/mne/engine/launcher/launcher.cpp` |
| 131 | 1,307 / 1,438 | `src/libs/mne/fwd/source_space/source_space.cpp` |
| 125 | 1,315 / 1,440 | `src/apps/mne_analyze/core/analyze_session.cpp` |
| 123 | 937 / 1,060 | `src/libs/mne/viz/app/application.cpp` |
| 122 | 749 / 871 | `src/apps/mne_scan/ui/scan_signal_views.cpp` |
| 114 | 992 / 1,106 | `src/apps/mne_analyze/core/analyze_file_content.cpp` |
| 111 | 651 / 762 | `src/apps/mne_analyze/app/analyze_brain_scene.cpp` |
| 109 | 1,536 / 1,645 | `src/libs/mne/io/fiff/fiff_stream.cpp` |
| 103 | 1,208 / 1,311 | `src/libs/mne/viz/panels/form_view.cpp` |
| 102 | 519 / 621 | `src/apps/mne_launcher/ui/launcher_catalog_figure.cpp` |
| 96 | 931 / 1,027 | `src/apps/mne_scan/ui/scan_modality_views.cpp` |
| 86 | 685 / 771 | `src/libs/mne/io/hdf5/hdf5_storage.cpp` |
