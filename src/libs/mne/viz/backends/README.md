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
| `sdl/` | `mne_viz_sdl` | `mne::viz::sdl` | host (SDL3 window and input) and an offscreen GPU renderer; frames drawn with the SDL3 GPU API or the software renderer of mne_viz. The only user of SDL: its public headers name no SDL type. Built with `-DBUILD_VIZ_SDL=ON` |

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
- A backend is the only library that may use its toolkit; only `qt/` uses Qt.

A new backend goes into `backends/<name>/` as library `mne_viz_<name>` with namespace `mne::viz::<name>`, and
into the "visualization backends" layer of `dependency_policy.json`.
