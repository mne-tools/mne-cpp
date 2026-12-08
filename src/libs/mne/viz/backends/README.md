# Backends of mne_viz

`mne_viz` (`src/libs/mne/viz`) describes what the viewers show and how they behave without a GUI toolkit:
figures as display lists, the logic of the trace and brain views, GPU frame descriptions (`gpu/GPUFrame`)
with a built-in software renderer, settings forms and view models. A backend makes that visible with one
toolkit or graphics API. It provides one or both of:

- **a renderer** that executes `mne::viz::GPUFrame`s (and draws display lists) on a GPU API, and
- **a host**: windows, input translated to `mne::viz` input events, timers, and widgets built from
  `mne::viz::SettingsForm`s and the view models. A host implements `mne::viz::RenderSurface` (host/render_surface.h) and drives
  any `mne::viz::RenderSurfaceClient`, e.g. the trace view's `TraceViewClient` (host/trace_view_client.h).

| Backend | Library | Namespace | Provides |
|---|---|---|---|
| `qt/` | `mne_viz_qt` | `mne::viz::qt` | host (Qt windows and widgets) and renderer (QRhi: Metal, Vulkan, Direct3D, OpenGL) |
| `sdl/` | `mne_viz_sdl` | `mne::viz::sdl` | host (SDL3 window and input) and renderer (the SDL3 GPU API: Metal, Direct3D 12, Vulkan; an offscreen renderer); frames without a GPU drawn by the software renderer of mne_viz. The only user of SDL: its public headers name no SDL type. Built with `-DBUILD_VIZ_SDL=ON` |

## The parts of a backend (D44)

Every backend consists of the same three parts, one directory each, and nothing else
(`scripts/quality/check_backend_structure.py`, policy `scripts/quality/backend_structure_policy.json`):

| Part | Qt (`qt/`) | SDL (`sdl/`) |
|---|---|---|
| `host/`: the `WorkbenchHost` and `RenderSurface` implementation - windows, input, run loop | `QtWorkbenchHost`, `WorkbenchWindow`, `RenderSurfaceView` (a QRhiWidget; as a QWidget it also offers the file dialogs, clipboard, input method and pointer shapes of the surface), Qt input translation, `QtDispatcher` | `SDLHost` |
| `renderer/`: the `GPUFrame` renderer | `RhiFrameRenderer` (QRhi), `ScenePainter` (figure textures with QPainter) | `SDLGPURenderer` (SDL3 GPU API), its precompiled shaders, `SDLOffscreenRenderer` |
| `services/`: dialogs, clipboard, input methods, pointer shapes, theme, settings | `QtTheme`, `QtSettingsStore`, Qt conversions, `SVGWriter` (SVG export of QPainter-drawn native widgets, left for the raw data view of MNE Analyze 2.x, TASK 16) | pointer shapes, clipboard, text input (the native file dialogs run in `SDLHost`'s event loop) |

plus the build file and the access and export headers at the top. Everything a view computes or draws - figures, the
trace and brain views, forms, panels, charts, the workbench - is in `mne_viz`; the 3-D brain scene
(`viz::BrainSceneView`) replaced the Qt-only 3-D stack of `viz_qt` (T18.9), and the charts with `viz::ChartFigure` in a
`viz::FigureView`, panels in a `viz::PanelView` and `viz::RawTraceBuffer` replaced its plot widgets, `PanelWidget`
outside MNE Analyze and `ChannelDataModel` (T18.10). `viz_qt` still holds the QWidget forms and views and Qt item
models that only MNE Analyze 2.x uses (`kit/` widgets, `viewers/`, `detail/map_value.h`); the policy lists them for
TASK 16, which retires that application, and the list may only shrink (the files only MNE Analyze Studio used went
with it, T15.7).

## Shaders

The shaders belong to `mne_viz`: GLSL in the Vulkan dialect, one `.vert` and `.frag` per shader id of `GPUFrame`, in
`src/libs/mne/viz/gpu/shaders`; their C++ twins for the software renderer are in `gpu/detail/software_shaders.cpp`.

- `viz_qt` compiles them at build time with `qt_add_shaders` (Qt's `qsb`) into resources under `:/` and
  `:/disp/shaders/viewers/helpers/shaders/`, where `RhiFrameRenderer` looks them up by id.
- `viz_sdl` gets them precompiled in `sdl/renderer/sdl_gpu_shaders.inc` (SPIR-V for Vulkan, MSL for Metal, DXIL for
  Direct3D 12, with SDL's resource layout), generated without Qt by `scripts/viz/generate_sdl_shaders.py` with
  glslang and SDL_shadercross at the commits of `scripts/viz/shader_tools.json`, which
  `scripts/viz/build_shader_tools.sh` builds. Building needs no shader compiler; a CI job regenerates the file bit
  for bit.

`test_viz_backend_conformance` draws one scene per shader with the software renderer, SDL GPU (every driver usable on
the machine) and QRhi, compares the images within the tolerances recorded in `src/tests/common/backend_conformance.h`,
and checks that the SPIR-V of `qsb` and of glslang bind the same resources.

Both backends also run whole applications: `mne::viz::WorkbenchHost` (`workbench/workbench_host.h`) is the
toolkit-free interface of an application window - run loop, windows of detached tiles, menus, close request, posted
tasks, frame times - implemented by `qt::QtWorkbenchHost` (Qt, native menus) and `sdl::SDLHost` (SDL3, menus drawn by
the application). An application writes its window logic once against it and chooses the backend at run time, e.g.
`mne_scan --backend qt|sdl`; one source file per backend makes the host, and the build generates the table of the
backends built, so no `#ifdef` is needed (see `src/apps/mne_scan/app`). MNE Inspect and the other workbench
applications reuse it.

Rules, enforced by `scripts/quality/audit_dependencies.py` through `scripts/quality/dependency_policy.json`:

- A backend depends on `mne_viz` (and the data libraries), never on another backend.
- `mne_viz` never includes from `backends/`.
- A backend is the only library that may use its toolkit; only `qt/` uses Qt, and nothing on the SDL side (`sdl/`, the
  shader generator and its CI workflow) mentions Qt (`check_headers.py`, rule `toolkit`).

A new backend goes into `backends/<name>/` as library `mne_viz_<name>` with namespace `mne::viz::<name>`, with the
parts `host/`, `renderer/` and `services/`, into `backend_structure_policy.json` and into the "visualization
backends" layer of `dependency_policy.json`.
