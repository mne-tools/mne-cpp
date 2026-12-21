# Beauty and consistency audit of all applications (21 December 2026)

Audit of MNE Browse, MNE Analyze, MNE Inspect, MNE Scan, MNE Anonymize, MNE Digitize, MNE Launcher and their browser
builds against the layout model and the checklist of
[ux-consistency-audit.prompt.md](../../../.github/prompts/ux-consistency-audit.prompt.md). The audit changes no source.

> Completed 22 December from audit checkpoint `9bfdd4c72c`. Desktop evidence and static browser review only;
> proposed fixes are not implemented. First address misleading task states, lost work, obscured measurements
> and unreadable consent. A passing journey can still show the wrong view.

## 1. Setup

- Commit `0821dd34fd` (staging, "MAINT: generated pages and reports after MNE Scan's agent rights (D67)") for MNE
  Browse, MNE Analyze, MNE Inspect, MNE Scan, MNE Digitize and MNE Launcher; the audit was then rebased onto `8885c1ae35`
  ("DOC: MNE Anonymize's manual names the inverse operator check_anonymize.py checks"), whose changes since touch MNE
  Anonymize (audited on `8885c1ae35`) and one macOS-only line of the Qt host, so the other screenshots stand.
- macOS 27.2.1 (arm64, Apple Silicon, Retina 2560 × 1664), system language German.
- Existing build: `build/developer-dynamic` of the worktree, Release, `CCACHE_DISABLE=1`, both backends
  (`BUILD_VIZ_SDL=ON`, Qt 6 dynamic, SDL 3 of Homebrew) as the `developer-dynamic` preset. No new build.
  On resumption only Anonymize was run, Qt offscreen with `nice -n 20` and the four thread limits set to 2.
  The Qt log notes missing QRhi and a font fallback; these are software screenshots, not native GPU/font tests.
  The SDL menu strips use the pre-refresh captures, including Anonymize; its task plates are from the newer binary.
- The audit captures used `MNE_CPP_SETTINGS_DIR=<fresh folder>`, `MNE_CPP_UPDATE_CHECK=0`, `MNE_CPP_OPEN_URLS=0`
  and a scratch `HOME`, on a private copy of the MNE sample data (nothing was written into `resources/data` or
  `~/mne_data`).
- Screenshots: `ui.screenshot` over `--control` (drawn offscreen through `mne_viz`) at 1000 × 700 ("narrow") and
  1600 × 1000 ("wide"), light and dark, with no data, with the sample data and in the middle of the main task.
  - `--backend qt` shows the macOS look: the menus are native, so the window has no menu bar.
  - `--backend sdl` with SDL's dummy video driver has no native menu bar and draws its menus above the window: this is
    the look of Windows and Linux.
  - The native macOS menu bar was read with the accessibility API (System Events) from a real window.
- The control channel gave the menus (`ui.menus`), the commands of the window (`ui.commands`), the registry
  (`control.registry`), the tools (`ui.tool.list`), the dock (`ui.dock.list`) and the window state (`ui.inspect`).
- Retained desktop captures and JSON: `build/uxaudit/shots2/<app>/{qt,sdl}/`, driver `build/uxaudit/audit.py`
  (local, not required to read this report). The Anonymize plates supersede its original images. The narrow/wide
  headings give capture dimensions, not the reduced sizes in this report. Additional plates use the 21 December
  replay artifacts (session `cffcc908`, `files/scenarios`) and cached manual PNGs from `doc/website/static/img/manual/auto`.
  Their exact build hashes are unverified; the older layout and newer channel badge must not be read as one build.
  No browser, file manager or dialog was opened on resumption. Dialog evidence below is from earlier captures.
- All embedded figures were visually reviewed. Image review can check visible anatomy and labels, not numerical
  parity, real hardware or clinical placement. No new scientific oracle comparison or test suite was run.

## 2. Side-by-side comparison

Columns are in screenshot order. **✓** observed for the stated check, **✗** gap, **~** partial, **n/a** not
applicable, **?** unverified. Numbers refer to UX findings; **s** means source evidence only. A menu tick means
advertised, not that a hardware keystroke worked. The application plates in §§2.1–2.7 are the visual evidence.

![1000 px SDL menu and top bars: Browse, Analyze, Inspect, Scan, Anonymize, Digitize, Launcher](ux-consistency/desktop-menus.png)

| Layout and visual checks | Browse | Analyze | Inspect | Scan | Anonymize | Digitize | Launcher |
|---|---|---|---|---|---|---|---|
| Left tool palette where needed | ✓ | ✓ | ✓ | ✓ | n/a | n/a | n/a |
| Help at foot | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✗53 |
| Tool options/readouts above tiles | ✓ | ~32 | ~32 | ✓ | n/a | n/a | n/a |
| One right dock, stacked tabs | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ~ single panel |
| Arrange grid/tabs | ✓ | ✓ | ~ menu | ✓ | ✓ | ✓ | n/a |
| Drag, resize, drop compass, restart persistence | ? | ? | ? | ? | ? | ? | ? |
| Workflow steps present and readable narrow | ~10 | ~10 | n/a | ~10 | ✓ | ~48 | n/a |
| Task visible, correct object/state | ~20 | ✗24 | ~36 | ✗41 | ✗44 | ✗47 | ✗51 |
| File/device/task status at foot | ~12 | ✓ | ✓ | ✓ | ~44 | ✓ | ~51 |
| Agent state in status, clear scope | ~3 | ~3 | ~3 | ✗43 | ? | ~ badge | ✗52 |
| Shared icon style, accent, light/dark surfaces | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| Narrow labels, spacing, no collisions | ✗10 | ✗23 | ✗36 | ✗40 | ✗45 | ✗48 | ✗50 |
| Clear of floating notices in plates | ✓ | ✓ | ✗34 | ✗40 | ✓ | ✓ | ✓ |
| Axes, units, legends and numeric formatting | ✗6–8 | ✗25–26 | ~38 | ~40 | ~45 | ✗48 | n/a |
| Meaning independent of colour | ? | ~26 | ? | ✗43 | ✓ text + ticks | ✗49 | ✓ text + icons |
| Actionable disabled/error feedback | ~9 | ~27 | ✗35 | ~46 | ~46 | ~46 | ~51 |
| Same menu/palette/panel/manual wording | ✗17 | ✗17 | ✗35 | ✗42 | ✗19 | ~4 | ✗53 |

| Platform and input checks | Browse | Analyze | Inspect | Scan | Anonymize | Digitize | Launcher |
|---|---|---|---|---|---|---|---|
| macOS native menu conventions | ✗1 | ✗1 | ? | ? | ? | ? | ? |
| Drawn File/Edit/View/Window/Help | ✓ | ~23 | ✓ | ✗42 | ✓ | ✓ | ✓ |
| Alt/F10 entry in SDL | ✓s | ✓s | ✓s | ✓s | ✓s | ✓s | ✓s |
| Open primary document (Ctrl+O) | ✗4 | ✓ | ✓ | ✓ | ✓ | ✗4 | n/a |
| Session/project Save / Save As | ✓ / ✗ | ✓ / ✗ | ✗37 / ✗ | ✓ / ✓ | ✓ / ✗ | ✓ / ✗ | ✓ / ✗ |
| Close window / Quit (Ctrl+W / Q) | ✗ / ✓ | ✗ / ✓ | ✗ / ✓ | ✓ / ✗42 | ✗ / ✓ | ✗ / ✓ | ✗ / ✓ |
| Undo / Redo | ✓ | ✓ | ✓ | ✗42 | ✓ | ✓ | ~ disabled |
| Edit: Cut, Copy, Paste, Select All in menu tree | ✗1 | ✗1 | ✗ | ✗42 | ✗ | ✗ | ✗ |
| Find (Ctrl+F) | ✗ | ✗ | ~35 | ✗ | ✗ | ✗ | ✗ |
| Zoom in/out/fit menu and focused view | ~9 | ~ menu | ~ menu | ✗42 | ✗46 | ✗46 | n/a |
| Full screen / Settings shortcuts in tree | ✗59 | ✗59 | ✗59 | ✗59 | ✗59 | ✗59 | ✗59 |
| Help F1 / palette Ctrl+K | ✓ | ✓ | ✓ | ✓ / ✗42 | ✓ | ✓ | ✓ |
| Recent entries surface / file drop | ~19 / ✓s | ✓ / ✓s | ✓ / ✓ | ✓ / ? | ~19 / ✓s | ✓ / ✓s | n/a |
| Protect unsaved changes on replacement | ~58 | ✗58s | ? | ? | ✗58s | ✗58s | ? |
| Close/quit with pending work | ~5 | ✗30 | ? | ~ warning (s) | ? | ? | ? |

`ui.menus` is the portable tree, before native host additions (UX-001); Ctrl here denotes the portable modifier.
`WorkbenchRoot` handles menu entry and the SDL host translates Alt release. `WorkbenchShell` handles Escape, Tab,
Return and Space; the Browse dialog captures show a focus ring on **Cancel**, not proof that Return discards work.
No end-to-end Tab order, focus return, actual Alt/shortcut delivery, native search, screen reader, target-size,
scrolling or desktop WCAG AA pass is claimed **for any app**. Nor do welcome lists prove recent-file persistence.

| Browser checks (static only) | Browse | Analyze | Anonymize | Inspect / Scan / Digitize / Launcher |
|---|---|---|---|---|
| Index, shell, manifest and module present | ✓ | ✓ | ✓ | n/a |
| Theme preference, load and isolation messages | ✓s | ✓s | ✓s | n/a |
| Canvas focus cue and live status semantics | ✗54 | ✗54 | ✗54 | n/a |
| Error contrast light / dark | ✗55 / ✓ | ✗55 / ✓ | ✗55 / ✓ | n/a |
| File import/export plumbing / failure feedback | ✓s / ✗56 | ✓s / ✗56 | ✓s / ✗56 | n/a |
| Rendered layout and all interaction checks | ? | ? | ? | n/a |

### 2.1 MNE Browse

| | Light | Dark |
|---|---|---|
| Sample data, wide | ![](ux-consistency/browse-sample-wide-light.png) | |
| Average step (task), wide | | ![](ux-consistency/browse-task-wide-dark.png) |
| No data, narrow | ![Browse welcome](ux-consistency/browse-empty-narrow-light.png) | |
| Sample data, narrow | ![Browse traces](ux-consistency/browse-sample-narrow-light.png) | |

- Layout model: tools on the rail (Navigate, Zoom, Select span, Measure, Annotate, Event, with flyouts for Mark bad and
  Probe), Help at the foot, the context bar under the top bar, the step panel and the inspector stacked in the dock,
  steps in the top bar, tiles as tabs and splits. Window › Arrange works (grid, tabs); the dock collapses to its strip.
- The macOS menu bar of the default Qt window (read with System Events) differs from the SDL window and from the manual
  (UX-001). Help (F1) returns `https://mne-cpp.github.io/docs/manual/browse-raw` with `MNE_CPP_OPEN_URLS=0`.
- The agent badge **Agents may act** appears in the status bar once agents may act; the consent dialog is clipped
  (UX-003).
- Unsaved work: **Quit** asks with *Save…*, *Cancel* and *Quit without saving* (UX-005).
- Windows and Linux (SDL window, drawn menu bar): File, Edit, View, Process, Adjust, Window, Help.

  ![The drawn menu bar of the SDL window above the top bar](ux-consistency/browse-sdl-menubar.png)
- **About MNE Browse** opens as a panel in the dock (with the Help button of the rail lit), not as a dialog:

  ![About MNE Browse as a dock panel](ux-consistency/browse-about.png)

### 2.2 MNE Analyze

| | Light | Dark |
|---|---|---|
| Sample data (Results step), wide | ![](ux-consistency/analyze-sample-wide-light.png) | |
| Labels step (task), wide | | ![](ux-consistency/analyze-task-wide-dark.png) |
| No data and sample data, narrow | ![](ux-consistency/analyze-empty-narrow-light.png) | ![](ux-consistency/analyze-sample-narrow-dark.png) |

- Layout model: tools on the rail (Navigate, Zoom, Measure with a flyout, Draw label, Fiducial), Help at the foot, the
  context bar on top, one dock on the right with Files, Cookbook, the step panel and the inspector, the eleven steps
  of the MNE cookbook in the top bar, tiles as tabs and splits (Brain and Multimodal share a tab group). Window ›
  Arrange works; the dock collapses to an icon strip.
- The figures land where they should: the dSPM of the left auditory response lights the left superior temporal gyrus
  and Heschl's gyrus, the crosshair of the MRI sits at MRI (surface RAS) (−42.7, −20.7, 29.9) mm in the left
  temporal lobe, the label time courses of superiortemporal-lh and transversetemporal-lh peak at 98 ms. What a
  scientist misses: the brain has no colour bar and no threshold (UX-025), the label plot has no quantity on its y axis
  (UX-026).
- The inspector's title says **Source estimate** while it shows the coordinate transform the Files panel selected
  (UX-024).
- Menus: one menu per cookbook step (Preprocessing, Anatomy, Alignment, Forward, Covariance, Inverse, Results, Labels,
  Morph, Movie, Dipoles) between View and Window: sixteen menus fill the drawn menu bar of a 1000-pixel window up to its
  edge and crowd the macOS menu bar of a laptop with a notch (UX-023). MNE Browse groups the same kind of commands in
  *Process* and *Adjust*.

  ![The drawn menu bar of MNE Analyze at 1000 pixels: sixteen menus up to the edge](ux-consistency/analyze-sdl-menubar-narrow.png)
- The native macOS menu bar (System Events) has the same gaps as MNE Browse's (UX-001: no Cut/Copy/Paste/Select All,
  no Minimize/Zoom, F1, no Settings…), but here *About MNE Analyze* sits in the application menu while MNE Browse keeps
  it in Help: Qt moves it by a text heuristic, so the place differs between applications of one frame.
- **About** opens a dock panel named *Help* (MNE Browse: *About MNE Browse*); its description is cut off without a
  tooltip and it has no links (UX-002, UX-029):

  ![About as a dock panel: "About MNE Browse" in MNE Browse, "Help" in MNE Analyze](ux-consistency/about-panels-browse-analyze.png)
- The version is in the status bar ("MNE Analyze 3.0.0", 11 px grey at the right) and in the About panel only (UX-002).
- Unsaved work: after the sample data was opened and label time courses computed, the session reports `dirty: false`
  and Quit closes without asking (UX-030).
- The agent consent dialog is cut off as in MNE Browse (UX-003); the palette's labels differ from the menu's ("Make the
  BEM model" vs. *Make BEM Model…*, UX-017); the baseline of the evoked plot is red and its "0ms / Stimulus" label runs
  into the 100 ms cursor (UX-015); in the narrow window the stepper keeps names only for some steps and the welcome
  cards cut their titles ("Open the MN…") with the chevrons running into the buttons (UX-010); the Files panel's empty
  hint is cut off and says "Ctrl+…" on macOS (UX-011, UX-028).
- View › Tools and View › Panels list their entries alphabetically (Fiducial, Draw label, Measure, Navigate, …;
  Cookbook ⌘3, Files ⌘2, Inspector ⌘4, Step Panel ⌘1), not in the order of the rail and the dock (UX-031).
- The context bar's right side holds a sentence of instructions for two views ("Traces: drag through time, the wheel
  scrolls and zooms. Brain: a drag turns it, …") instead of the options and readouts of the active tool (UX-032).

### 2.3 MNE Inspect

| | Light | Dark |
|---|---|---|
| Raw and evoked dropped, wide | ![](ux-consistency/inspect-sample-wide-light.png) | |
| T1 dropped (task), wide | | ![](ux-consistency/inspect-task-wide-dark.png) |
| No data, narrow | | ![](ux-consistency/inspect-empty-narrow-dark.png) |
| Raw and evoked, narrow, drawn menu bar (Windows/Linux look) | ![](ux-consistency/inspect-sdl-sample-narrow-light.png) | |

- Layout model: tools on the rail (Navigate, Zoom, Measure with Probe in its flyout), Help at the foot, the context bar
  on top with live readouts of the MRI (*Crosshair 0.0, 0.0, 0.0 mm · MNI 1.1, −23.0, −33.6 mm*), one dock on the right
  (Filters, Files, the inspector), no stepper (MNE Inspect has no workflow, correct), tiles as tabs and splits.
- The figures land where they should: the axial, coronal and sagittal slices of T1.mgz are oriented and labelled L/R,
  A/P, S/I, the crosshair reads MRI surface RAS, scanner RAS, voxel and grey value; the evoked butterfly reads fT/cm on
  its axis. The red baseline and the clipped "0ms / St…" label of the butterfly repeat UX-015.
- The top bar differs from the other applications: a wide *Search commands* field and a *Time 0 ms* pill where MNE
  Browse and MNE Analyze show a search button with a ⌘K keycap (UX-033).
- A toast *Subject sample — Found beside sample_audvis_raw.fif in /Users/…* covers the evoked plot and the raw traces'
  scroll bar and was still there minutes later after the T1 was dropped; its path is cut without a tooltip (UX-034).

  ![The toast over the evoked plot](ux-consistency/inspect-toast.png)
- The dock's first panel is called *Filters* but holds an empty *Library* box with a lone *Open library…* button; the
  tile is *Library*, the menu *Filter Library…* (`⌘F`, disabled without a reason) (UX-035).
- The narrow window keeps the wide layout's four columns: the MRI shrinks to thumbnails, the evoked tile to 110 pixels
  ("Ev…", "Left…"), *File contents* to "Struc…" with its tree cut to "Le…", "Ri…" (UX-036).
- Menus: File has *Open Session* but no *Save Session*, while the welcome lists *Recent sessions*; Help has no *Check
  for Updates* (MNE Browse, MNE Analyze, MNE Anonymize and MNE Digitize have it) (UX-037). The commands of the shared
  brain view keep MNE Analyze's ids (`analyze.file.open`, `analyze.view.surface`) in MNE Inspect's registry.
- About is the *Help* dock panel with the cut description (UX-029); the consent dialog is cut off (UX-003); after the
  grant the status bar shows **Agents may act** at the right as in MNE Browse.
- The inspector writes negative zeros and explicit plus signs in the vox2ras-tkr rows ("−1.000 +0.000 −0.000 +128.0")
  and "256 × 256 × 256 × 1" for a single volume (UX-038).

### 2.4 MNE Scan

| 1000 × 700 | 1600 × 1000 |
|---|---|
| ![Scan narrow, both themes](ux-consistency/scan-narrow.jpg) | ![Scan wide, both themes](ux-consistency/scan-wide.jpg) |

Rows: Session, Replay Sample Data, Measure with Covariance focused. Light left, Dark right. `session.replay`
reaches Record: 7 then 9 averages, a divergent field map, time in ms and amplitude in fT/cm. The map's scale is
partly hidden. The rail, context bar (*Measure does not work in Covariance*), six steps, right Sources/Inspector
stack, Arrange grid/tabs and service status are recognizable. Narrow mode drops step names and reduces marker
names to keys and coloured ticks. Agent permission is in the **top** bar, not the usual status position.

The saved menu tree is File, View, Go, Acquisition, Recording, Devices, Digitizer, Digitization, Window, Help.
Start/Stop are F5/Shift+F5, Record/Stop Recording Ctrl+R/Ctrl+Shift+R, not one toggle. The
[manual](../../website/docs/manual/scan.mdx) groups recording controls under Ctrl+R. File distinguishes **Close
Window** from **Quit Acquisition Service…**. The latter is not a substitute for `app.quit`.

### 2.5 MNE Anonymize

| 1000 × 700 | 1600 × 1000 |
|---|---|
| ![Anonymize narrow, both themes](ux-consistency/anonymize-narrow.jpg) | ![Anonymize wide, both themes](ux-consistency/anonymize-wide.jpg) |

Open → Review → Write, light left and dark right. Refreshed from the rebuilt Qt binary, **not** the earlier
five-field captures: `anonymize.open` on a fresh copy of `sample_audvis_raw.fif` reports seven changed fields;
`ui.invoke(step.write)` actually wrote a separate 128,461,336-byte FIFF. The Log, Written chip and output agreed.
This verifies the interaction, not de-identification of the output. No overwrite or error dialog was exercised.

Files is a selectable **tile**, not a second dock; Fields and Inspector stack at right. No drawing tools are
needed. File › Open FIFF Files (Ctrl+O), file drop handler, Save Session (Ctrl+S) and Write Anonymized Files
(Ctrl+Return) have distinct purposes. The Options form explains why Days back is disabled. At 1000 px the footer
starts mid-word, *Recent setups* conflicts with *Open a session* and Ctrl+K appears beside ⌘K (UX-010/011/019).

### 2.6 MNE Digitize

| 1000 × 700 | 1600 × 1000 |
|---|---|
| ![Digitize narrow, both themes](ux-consistency/digitize-narrow.jpg) | ![Digitize wide, both themes](ux-consistency/digitize-wide.jpg) |

Rows: Connect, simulated `colin27_1020` (seed 7) awaiting LPA, then 40 points (3 fiducials + 4 HPI + 33 EEG,
FC6 next). Light left, dark right. The head, Next point and Points are tiles; Order and Inspector share the right
dock. Space takes the named point. The disabled reference check explains its prerequisite. Six steps, a bottom
frame indicator and Undo/Redo history suit the task. Ctrl+S saves a session; the final Save step invokes **Save
Digitization** (Ctrl+E), not that session command. Use **Export Digitization…** consistently here and in Scan
(UX-004). Simulator only; live hardware and the unsaved-points close path were not tested.

### 2.7 MNE Launcher

| 1000 × 700 | 1600 × 1000 |
|---|---|
| ![Launcher narrow, Settings closed and open](ux-consistency/launcher-narrow.jpg) | ![Launcher wide, Settings closed and open](ux-consistency/launcher-wide.jpg) |
| ![Scenario catalog, twelve available components](ux-consistency/launcher-catalog.png) | ![Scenario list after installation](ux-consistency/launcher-installed.png) |

Top pair: SDL drawn menus, light left and dark right, no catalog then `rail.settings`. Launcher is SDL-only by
build design. A single Catalog with a right Settings dock needs neither workflow steps nor drawing tools. Bottom
pair: separate 1440 × 900 `install-and-update` fixture, **not** a channel check. Install becomes Open for Analyze
and the runtime is listed separately; sensible type icons and text distinguish actions. The fixture has the newer
version/channel badge and “Nothing to update” with zero installed. It does not retest the **no catalog** case.
No downloads, launches, background changes or tray interactions were performed for this audit.

### 2.8 Browser builds · static evidence only

[Application selection](../../../src/apps/CMakeLists.txt) excludes Inspect, Scan, Digitize and Launcher under
`WASM`; these are **n/a**, not four failed launches. The existing `build/wasm_build.log` ends 798/798, exit 0.
`out/wasm/build_info.txt` identifies `a8da33391b`, Emscripten 7.0.5, 21 December. This predates the Anonymize
changes; the shared page and SDL browser service sources match the audit base. No browser, server or smoke test
was run. There are **no rendered browser screenshots** here; desktop SDL images are not substitutes.

| Page in `out/wasm/bin` | JS / Wasm / preload bytes | Task boundary from the [online manual](../../website/docs/manual/online.mdx) |
|---|---|---|
| `mne_browse.html` | 274010 / 8872606 / 111030 | Pick recording → edit/average → save or download. |
| `mne_analyze.html` | 286240 / 13790098 / 8850862 | Pick files or subject folder → inspect/estimate; external FreeSurfer reconstruction stays desktop-only. |
| `mne_anonymize_gui.html` | 255786 / 5862156 / none referenced by JS | Pick FIFF → review → download copies; refreshed desktop behaviour is not verified in this module. |

Checked index targets, local page references, JS presence, Wasm magic, manifest start URLs, matching titles and
1024 × 1024 icon dimensions. All three use the [same shell](../../../scripts/wasm/shell.html.in): system light/dark,
local-file notice, loading progress, isolation guidance, canvas focus on first frame, and settings sync through
IndexedDB. The [SDL bridge](../../../src/libs/mne/viz/backends/sdl/services/sdl_browser_services.js) reads files
into memory and offers a save handle or a download. This is evidence of wiring, not successful I/O. Canvas menus,
shortcut conflicts, drag/drop, small windows, assistive technology, persistence, actual downloads and parity of
scientific displays remain **unverified** for all three.

## 3. Findings

**59 findings: 12 High, 32 Medium, 15 Low.** Read the High group first: consent and work preservation
(003, 058, 056), live visibility (040, 041), incorrect state or identity (024, 044, 047, 051, 052), then access to
controls (001, 050). Medium covers broken conventions, Low polish. IDs stay in discovery order for handoff.
Application-level evidence for grouped details is in §2: Browse 001–022, Analyze 023–032, Inspect 033–038,
manuals 039, Scan 040–043, Anonymize 044–046, Digitize 047–049, Launcher 050–053, browser 054–057. A shared
finding identifies a common repair site, not a claim that every app reproduced the example.

| ID | Severity | Applications | Finding |
|---|---|---|---|
| UX-001 | High | Browse, Analyze (Qt macOS observed) | Application menu roles vary; standard Edit and Window actions are missing and Help uses F1 rather than ⌘?. |
| UX-002 | Medium | Desktop identity and help | Version, channel, project links and update access are not consistently discoverable from the application name or About. |
| UX-003 | High | Browse (shared dialog) | The agent consent dialog cuts its message off mid-sentence and its *Always allow agents to act in MNE B…* button runs under *Cancel*: a person cannot read what they grant. |
| UX-004 | Medium | Browse, Digitize, Launcher vs. the others | `Ctrl+O`/`⌘O` opens a *session* in MNE Browse; the raw file is on `⇧⌘O`. The manual says `Ctrl+O` opens what the application works on, as in MNE Analyze and MNE Inspect. |
| UX-005 | Medium | Browse (shared dialog) | The unsaved-work dialog says *Save…*, *Cancel*, *Quit without saving*, with the destructive button red at the default (right) place; the platforms expect *Save*, *Don't Save*, *Cancel*, with Save as the default. |
| UX-006 | Medium | Browse | Raw traces have no amplitude scale (no scale bar with fT/cm, fT, µV per channel type); the context bar reads "×1 amplitude". |
| UX-007 | Medium | Browse | The Averaging panel's sliders do not show their values (all rejection sliders sit at their left end for 4000 fT/cm, 4000 fT, 0 µV and 150 µV; *Epoch start* −0.200 s at the right end), and *EEG 0 µV* means "no rejection" without saying so. |
| UX-008 | Medium | Browse | One quantity in several formats on one screen: the epoch in s with three decimals in the panel and in ms on the plot; the duration as "4 min 38 s" (top bar, inspector) and "277.7 s" (status bar); the sampling rate as "600.6 Hz" and "600.615 Hz"; the notch as "notch 60" without Hz. |
| UX-009 | Medium | Browse | In the Average step the Measure tool "does not work in Averages" and View › Zoom In/Out/Fit stay enabled but refuse ("Averages does not zoom this way"): latency and amplitude of an evoked response, what a scientist measures most, cannot be measured in the step made for it. |
| UX-010 | Medium | Browse (shared tiles) | Narrow window: the empty-state text of a tile is clipped at both edges instead of wrapping; the stepper drops the names of steps 7 and 8 to bare numbers; the welcome cards truncate without a tooltip. |
| UX-011 | Low | Browse (shared welcome) | The welcome hint says "press Ctrl+K" next to ⌘K keycaps on macOS. |
| UX-012 | Low | Browse | The status bar says "No recording" while no file is open; MNE Browse does not record. |
| UX-013 | Medium | Browse | Channel types are written four ways: "306 MEG and 60 EEG" (welcome), "60 eeg · 1 eog · 204 grad · 102 mag" (inspector), "MEG grad, MEG mag, STIM, EEG, EOG" (overview), "Gradiometers, Magnetometers, EEG" (butterfly). |
| UX-014 | Low | Browse | The labels of the overview strip under the traces overlap and are tiny; in Dark they are low in contrast. |
| UX-015 | Low | Browse | The butterfly shades the baseline red and writes "0ms" (no space) in red: red reads as an error or a rejection. |
| UX-016 | Low | all (shared palette) | The command palette starts with the group *Automation*, gives every entry the same ⌘ icon and shows the registry's developer text ("Agents on the control channel (mne_mcp) may then run…"). |
| UX-017 | Low | all (shared) | One action, two spellings: palette "Toggle inspector", "Reset layout", "Command palette", "Open session…" vs. menu "Inspector", "Reset Layout", "Command Palette", "Open Session" (a dialog without "…"); View › Tools mixes "Mark bad", "Select span" with title case. |
| UX-018 | Medium | all (shared View menu) | View lists *Step Panel* and *Inspector* twice: under View › Panels (`⌘1`, `⌘2`, bring to front) and directly (`⌥⌘S`, `⌥⌘I`, show/hide), with the same names. |
| UX-019 | Low | Browse | The welcome lists "Recent setups"; MNE Browse calls them sessions everywhere else. |
| UX-020 | Medium | Browse | The Data step opens with two empty tiles ("No averages yet", "No filter") beside the raw traces: in the narrow window the traces get 40 % of the width. |
| UX-021 | Low | Browse (shared dock) | The step panel and the inspector share the dock's height half and half: the Averaging panel is cut after *Rejection* and in the narrow window shows two rows. |
| UX-022 | Low | Browse (SDL on macOS) | The SDL window's native menu loses the PgUp/PgDn shortcuts of Previous/Next Page. |
| UX-023 | Medium | Analyze | One top-level menu per cookbook step: sixteen menus fill the drawn menu bar to its edge at 1000 pixels and crowd the macOS menu bar; MNE Browse puts the same kind of commands in *Process* and *Adjust*. |
| UX-024 | High | Analyze (shared inspector) | The inspector's title says *Source estimate* while it shows the coordinate transform selected in the Files panel. |
| UX-025 | Medium | Analyze | The brain shows the dSPM without a colour bar, threshold or value readout: the colours cannot be read as values. |
| UX-026 | Medium | Analyze | The label time-course plot labels its y axis only with its extremes ("18.4", "−0.0449", the latter cut by the axis) and no quantity; it writes "time (ms)" in monospace, while the evoked plot beside it writes "Time (ms)" and "fT/cm" in the text face; its legend fills a quarter of the tile. |
| UX-027 | Low | Analyze | The Labels panel shows an empty *Labels* field while three labels are open ("3 label(s) · 3"), a *Running* section that says "Idle" and "Nothing runs now", and a pink disabled *Cancel* without a reason. |
| UX-028 | Low | Analyze, Inspect (shared Files panel) | The Files panel shows file names in boxes that look like editable fields; its empty hint is cut off ("Open a file with File › Open File (Ctrl+…") without a tooltip. |
| UX-029 | Medium | all (shared About) | About is a dock panel named *About MNE Browse* in MNE Browse and *Help* in MNE Analyze; its rows are cut off without a tooltip. |
| UX-030 | Medium | Analyze | After the sample data was opened and label time courses computed, the session is not marked changed and Quit closes without asking. |
| UX-031 | Low | all (shared View menu) | View › Tools and View › Panels sort their entries alphabetically instead of in the order of the rail and the dock, so the `⌘n` of the panels read 3, 2, 4, 1. |
| UX-032 | Low | Analyze, Inspect | The context bar's right side shows a sentence of mouse instructions for two views instead of the options and readouts of the active tool. |
| UX-033 | Medium | Shared top bar | Search alternates between field and button. At 1000 px the compact keycap shows only ⌘, unlike Inspect's full ⌘K hint. |
| UX-034 | Medium | Inspect (shared toasts) | An information toast covers the evoked plot and the scroll bar of the raw traces, stays for minutes and cuts its path without a tooltip. |
| UX-035 | Medium | Inspect | The panel *Filters* holds an empty *Library* box with a lone *Open library…* button; panel, tile and menu name one thing three ways; *Filter Library…* is disabled without a reason. |
| UX-036 | Medium | Inspect (shared tiles) | The narrow window keeps four tile columns: MRI thumbnails, a 110-pixel evoked tile ("Ev…"), the file tree cut to "Le…", "Ri…". |
| UX-037 | Medium | Inspect | File has *Open Session* but no *Save Session* (the welcome lists recent sessions); Help has no *Check for Updates*. |
| UX-038 | Low | Inspect (shared inspector) | Matrices in the inspector show negative zeros and explicit plus signs; a single volume reads "256 × 256 × 256 × 1". |
| UX-039 | Medium | Analyze and Inspect manuals | Empty tiles dominate the MRI illustrations. The Analyze BEM and electrode shots explain missing layers, but cannot demonstrate placement. |
| UX-040 | High | Scan, shared toasts | Setup and agent notices obscure live measurements, including the spectrum during recording. |
| UX-041 | High | Scan, service-driven recording | REC and Stop recording appear above Welcome instead of a monitor in the live journey. |
| UX-042 | Medium | Scan | No Edit or View › Command Palette; the common palette and quit commands fail. Help and grant commands use different ids. |
| UX-043 | Medium | Scan | Agent permission moves to the top; marker labels disappear at narrow widths and the manual does not distinguish the stop chord. |
| UX-044 | High | Anonymize | Review says “7 fields replaced” and “WRITTEN” while the file is still “1 to write”. The Write step itself executes the batch. |
| UX-045 | Medium | Anonymize | Narrow preview elides both sides of the comparison and the inspector destination while Log reserves space. |
| UX-046 | Medium | Anonymize, Digitize, Scan | Zoom requests reject the focused Log, Head or Evoked view; the shared hint sends users of text tables to traces. |
| UX-047 | High | Digitize | After a montage change, Order still says 94 electrodes while the sample task says 61/61. |
| UX-048 | Medium | Digitize | Narrow mode loses point instructions, progress, coordinates, visible distance units and the head legend. |
| UX-049 | Medium | Digitize | Point type and threshold exceptions rely on colour in the scene or table; the scope of a clear check is ambiguous. |
| UX-050 | High | Launcher | At 1000 px the channel picker and Update all cover catalog filters, especially with Settings open. |
| UX-051 | High | Launcher | “No catalog yet” and green “Up to date” coexist without a successful check. |
| UX-052 | High | Launcher | “Agents: allowed” beside an off switch or “Agents may act” conflates client access with a per-app grant. App names are cut off. |
| UX-053 | Medium | Launcher | The window calls itself MNE-CPP. About replaces rail Help; the File menu prioritizes sessions over catalog settings. |
| UX-054 | Medium | All three web pages | No visible canvas focus outline or accessible canvas name in the shell; dynamic loading messages lack announcement semantics. |
| UX-055 | Medium | All three web pages | Light loading errors have 3.65:1 contrast, below AA for 14 px text. |
| UX-056 | High | All three web pages | A failed file read or save-handle write can be reported only in the console, not as an actionable result. |
| UX-057 | Low | Browser manuals | Anonymize's manual still speaks of a future build; the build guide implies every page needs a preload. |
| UX-058 | High | Shared session applications | Open Session can replace dirty state and clear Undo without the close guard in the shared command path (static). |
| UX-059 | Medium | Desktop menus | Save As, Close, Find, full screen and Settings lack consistent discoverable menu shortcuts. |

### UX-001 · The macOS menus of the Qt window

What macOS and the manual ([app-window.mdx](../../website/docs/manual/app-window.mdx), *Menus*) expect: the application
menu with **About**, **Check for Updates…**, **Settings…** (`⌘,`), Services, Hide, Hide Others, Show All, Quit (`⌘Q`);
Edit with Undo, Redo, Cut, Copy, Paste, Select All; Window with Minimize (`⌘M`), Zoom, Bring All to Front and the
windows; Help with the search field and `⌘?`.

What the default Qt window has (System Events, MNE Browse; the other applications use the same frame):

```text
MNE Browse:  —, —, Services, —, Hide MNE Browse ⌘H, Hide Others ⌥⌘H, Show All, —, Quit MNE Browse ⌘Q
File:        … Open Session ⌘O, Save Session ⌘S, —            (ends with a separator: Quit moved away)
Edit:        Undo ⌘Z, Redo ⇧⌘Z, —, Add Annotation…, Add Event…, Set Bad Channels…  (no Cut/Copy/Paste/Select All)
Window:      Next View ⌃⇥, Previous View ⌃⇧⇥, —, Arrange ▸, —, Reset Layout          (no Minimize, Zoom, windows)
Help:        MNE Browse Help F1, —, Check for Updates, Agents ▸, —, About MNE Browse
```

The SDL window on macOS has *About MNE Browse* and *Check for Updates…* in the application menu, Cut/Copy/Paste/Select
All, the system's Window menu and *MNE Browse Help ⌘?*. Neither has *Settings…*.

Smallest change: give the shared menu description (`MenuItemDescription`, built in `src/libs/mne/viz/app`) roles for
about, update check, settings, quit, the standard edit actions and the window menu, and let
`qt::WorkbenchWindow::setMenus` map them to `QAction::AboutRole`, `ApplicationSpecificRole`, `PreferencesRole`,
`QuitRole` and the standard actions, as `detail::mac_menu_bar` of the SDL host does already; mark the Window menu as
the windows menu (`QMenuBar` on macOS) and give Help `⌘?` on macOS.

### UX-002 · Version and help in one place

Compare the [older About panels](ux-consistency/about-panels-browse-analyze.png), the status-only version in
§2.4 and the newer [Launcher catalog](ux-consistency/launcher-catalog.png). The latter already names the version
and channel beside the product. Use that shared identity control everywhere, including Scan's separate window:
open a keyboard-accessible popover with copyable build/version, manual, project and issue links and a clearly
scoped update action where supported. Keep Help › About as another route. Recheck each target before changing
it; the presence of a badge in later artifacts does not verify the popover or link destinations.

### UX-003 · The agent consent dialog

![The grant dialog of MNE Browse at 1600 × 1000: the message is cut after its second line, the "Always allow" button runs under Cancel](ux-consistency/browse-grant-dialog.png)

Reference: a confirmation shows its whole message; its buttons never overlap. Smallest change: the shared dialog of
`src/libs/mne/viz` measures the wrapped message and the buttons' natural widths and grows the dialog (or stacks the
buttons) instead of eliding them; a shorter alternative label (*Always Allow*) helps as well.

### UX-004 · What ⌘O opens

`⌘O` is *Open Session* in MNE Browse, MNE Digitize and MNE Launcher, *Open File…* in MNE Analyze and MNE Inspect,
*Open Project…* in MNE Scan and *Open FIFF Files* in MNE Anonymize. Smallest change: in every application `⌘O` opens the
application's document (raw data in MNE Browse) and sessions move to `⇧⌘O` or to *File › Open Session…*; the frame
should give `app.open` no default shortcut when the application declares its own open command.

### UX-005 · The unsaved-work dialog

![The quit dialog of MNE Browse: Save…, Cancel and a red Quit without saving at the default place](ux-consistency/browse-quit-dialog.png)

macOS: *Don't Save* at the left, *Cancel*, *Save* (default) at the right; Windows: *Save*, *Don't Save*, *Cancel*. The
destructive button should never be the default. Smallest change in the shared dialog: label the buttons *Save…*,
*Don't Save*, *Cancel*, order them by platform and make *Save…* the default (Return); the red style stays on
*Don't Save*.

### UX-006 to UX-009 · Units and the Average step

![The Averaging panel: sliders at their ends regardless of the value, EEG 0 µV for no rejection](ux-consistency/browse-averaging-panel.png)

- UX-006: a scale bar per channel type in the raw view (as MNE-Python's `raw.plot` shows a scale per type), and the
  context bar reads the scale in units ("grad 400 fT/cm").
- UX-007: sliders map their range to the value or are removed where a field alone is clear; *0 µV* becomes *off*.
- UX-008: one formatter per quantity in the shared frame (times in ms within an epoch, durations as "4 min 38 s" with
  the seconds on hover, rates with one decimal, units always).
- UX-009: Measure and Zoom work in the butterfly of averages (time and amplitude cursors, the time axis zooms), or
  the menu entries are disabled with the reason.

### UX-010 · Narrow windows

![MNE Browse at 1000 × 700 without data: steps 7 and 8 without names, the welcome cards truncated](ux-consistency/browse-empty-narrow-light.png)

Smallest change in the shared tile and stepper: empty-state text wraps within the tile; the stepper keeps the name of
the current step and shows the others' names as tooltips; elided text always gets a tooltip.

### UX-011 to UX-022

- UX-011: the welcome hint takes its text from `shortcut_text()` like its keycaps.
- UX-012: "No file" instead of "No recording" in applications that do not record.
- UX-013: one vocabulary in the frame: *MEG (grad)*, *MEG (mag)*, *EEG*, *EOG*, *Stim* in labels; the inspector's
  "eeg · grad" is MNE-Python's internal spelling and belongs in tooltips only.
- UX-014: the overview strip labels its rows once at the left, not over the trace.
- UX-015: shade the baseline in the neutral grey of the theme and write "0 ms".
- UX-016: the palette lists the recently used and the current step's commands first, groups in menu order, the
  tooltip text of the menus (not the registry's description).
- UX-017: one label per command id, used by menu, palette and registry (`label`), in title case for menus.
- UX-018: one entry per panel in View › Panels with a check mark and its `⌘n`; the show/hide toggles get distinct
  names (*Show Step Panel*, *Show Inspector*) or go.
- UX-019: "Recent sessions".
- UX-020: the Data step shows the raw traces alone; averages and the filter response appear in their steps.
- UX-021: the dock gives the step's panel the room it needs and the inspector the rest.
- UX-022: map PgUp/PgDn in `detail::mac_menu_bar` (NSPageUpFunctionKey, NSPageDownFunctionKey).

### UX-023 · One menu per step in MNE Analyze

Reference: the menu bar holds File, Edit, View, the application's few own menus, Window and Help; the workflow's steps
live in the stepper. Smallest change: one *Process* menu (as in MNE Browse) with a submenu per cookbook step in the
stepper's order, or *Anatomy*, *Source Analysis* and *Dipoles* as three menus; the commands keep their ids.

### UX-024 · The inspector's title

![The inspector titled "Source estimate" over the rows of the coordinate transform](ux-consistency/analyze-inspector-title.png)

Reference: the inspector's title names what it inspects. Smallest change in the shared inspector: the title comes from
the inspected object (*sample_audvis_raw-trans.fif · Coordinate transform*), not from the step's last result; the
object's card under it then needs no chip with its kind.

### UX-025 and UX-026 · Figures in MNE Analyze

![The label time courses: the y axis with its extremes only, monospace "time (ms)", a legend of nine lines](ux-consistency/analyze-label-plot.png)

- UX-025: the brain view shows a colour bar with the quantity (dSPM, F, or the unit of an MNE estimate), its limits and
  threshold, as `stc.plot` does in MNE-Python; a click on a vertex reads its value in the context bar.
- UX-026: the label plot uses the axes of the shared trace plot (as the evoked plot does): ticks on the y axis, the
  quantity and unit as its label ("dSPM"), "Time (ms)" in the text face; the legend groups lines by label (colour) and
  mode (dash) in two short keys.

### UX-027 to UX-032

- UX-027: the *Labels* field lists the open labels; "3 labels"; the Running section appears only while a job runs, and
  a disabled button says why in its tooltip.
- UX-028: file names as plain rows with a reveal or replace button; empty hints wrap.
- UX-029: one About panel in every application, named *About MNE …*, with rows that wrap (see UX-002 for its content).
- UX-030: computing a result marks the session changed, and Save Session stores the subject, files, estimate and views
  the welcome card promises; Quit then asks as in UX-005.
- UX-031: the menus list tools in the rail's order and panels in the dock's order (`⌘1` first).
- UX-032: the context bar shows the options of the active tool; mouse instructions go to the tool's tooltip and the
  manual.

### UX-033 to UX-038 · MNE Inspect

![MNE Inspect at 1000 × 700 with the drawn menu bar: four columns, the MRI as thumbnails, the evoked tile 110 pixels wide](ux-consistency/inspect-sdl-sample-narrow-light.png)

- UX-033: the [menu strips](ux-consistency/desktop-menus.png) show a width-dependent treatment, not an Inspect-only
  control. Anchor search consistently, keep the full chord or move it intact to the tooltip in compact mode and
  put live time in the context or status bar.
- UX-034: information toasts close by themselves after a few seconds, never cover a tile's plot area (they stack
  above the status bar at the dock's edge), and long paths get a tooltip or are shortened in the middle.
- UX-035: the panel is called *Library* and, while no library is open, shows an empty state with a hint and the
  button; *Filter Library…* says "Open a library first".
- UX-036: the frame's default layouts have a narrow variant: below a width, tiles fold into tabs (the drop compass's
  *center*) instead of shrinking under a usable size.
- UX-037: every application with sessions has *Open Session…*, *Save Session* and *Save Session As…*; *Check for
  Updates…* comes from the frame in every application (see UX-002).
- UX-038: one matrix formatter in the shared inspector (no "−0.000", no "+"), and volume dimensions without a time axis
  of one.

### UX-039 · Which “inspect” figures hide the data?

![Cached manual shots: Analyze T1 and Inspect T1 above, Analyze BEM and contacts below](ux-consistency/file-inspection.jpg)

The [shot manifest](../../website/screenshots/manifest.json) assigns all three `inspect-*` shots below to
**MNE Analyze**, not MNE Inspect. Each opens just one file and selects Files. These are cached 1440 × 900 manual
images, not evidence that every interactive open behaves this way.

- `mne-analyze/inspect-mri` and, separately, `mne-inspect/mri-dark`: the three oriented T1 planes and crosshairs
  **are present** but tiny; the surface RAS label is cut. *No subject* or *No library open* gets the main area.
  Focus the MRI tile, fold empty siblings into tabs (UX-036), and keep the coordinates legible at manual width.
- `mne-analyze/inspect-bem-dark`: the inspector lists three MRI-frame surfaces; Brain explicitly says *BEM surfaces
  hidden*. The [manual](../../website/docs/manual/analyze-files.mdx) describes this state intentionally. Keep it as
  a troubleshooting inset and show the next action, **View › Layers › BEM surfaces**, with the nested layers visible.
- `mne-analyze/inspect-electrodes-dark`: ten contacts in six leads, ACPC metadata, *Nothing in the MRI yet* and a
  request for the subject's T1. This is a useful guard, not a reason to plot unregistered points. Caption as metadata
  only; demonstrate placement separately only with a matching T1 and verified coordinate mapping, never the unrelated
  sample MRI. Neither surface nesting nor contact placement can be verified from these two images.

### UX-040 and UX-041 · A recording must stay observable

![Scan replay: live journey after start and record; explicit Record step with agent notices and a standalone evoked tile](ux-consistency/scan-recording.jpg)

- **040:** In §2.4 *Loading setup* masks covariance and the positive end of the topography scale; at 1000 px it
  reaches the raw channels too. Below left in the journey plate, four *Agent 'mne mcp' acted* notices cover the
  spectrum, not just whitespace. The lower right is a **tile-only** capture (`replay-averages`, GFP peak 88 ms),
  not proof that the full window is clear. `ScanWindow::load_setup` specifies 2500 ms but the saved offscreen
  snapshots still list `loading` after the driver's 25 s wait and again after Measure. Real-window expiry is
  unverified. Fix UX-034 centrally: reserve space **outside** plots, coalesce routine notices into a counted status
  item with history and clear progress on completion. Keep alarms, recording identity and Stop continuously visible.
- **041:** Top row: [live-journey](../../../src/tests/workflows/mne-scan/live-journey.scenario.json) calls
  `setup.load`, `scan.start`, waits for blocks, then `recording.start`. The start frame alone could be early;
  the recording frame has a running service, triggers, REC, filename and Stop, yet Session is selected, with
  *Welcome to MNE Scan* and *No view*. `ScanWindow::update_welcome` keys off the step. In contrast
  [agent-journey](../../../src/tests/workflows/mne-scan/agent-journey.scenario.json) explicitly invokes
  `step.record` before recording (lower left), and window-driven replay also shows plots. This is not evidence
  of lost samples or a universal start failure. On transition to recording from idle Welcome, expose Record with
  a live tile or an explicit waiting/error state; if deliberately viewing another step offer **Show live views**.
  Assert visible content in the original journey without adding a navigation command that masks the defect.

### UX-042 and UX-043 · Finding commands while acquiring

- **042 (§2.4):** The search control and palette **exist** (`ScanWindow::update_palette_and_menus`, shell
  `palette.open`). It is `ui.invoke(view.palette)` and the RPC `app.quit` that returned `unknown_command`;
  physical ⌘K was not tested. Use shared menu roles for Edit, View › Command Palette and Help, including the
  normal About/grant ids instead of `help.about`/`agent.grant`. Map application quit to the guarded **window**
  close path, never silently stop the service. Preserve Scan's graded consent and recording-close warning.
- **043 (both plates):** Give observe/session/remembered permission a stable text badge beside Alerts; retain the
  separate recording banner. At narrow width keep short marker names beside 1/2/M (not colour alone). Show the
  two distinct recording shortcuts in the manual and in the current action's tooltip.

### UX-044 to UX-046 · Preview, commit and view capabilities

- **044:** Compare §2.5 middle and bottom rows. The [manual](../../website/docs/manual/anonymize.mdx) documents
  that Write runs the batch; other steppers generally navigate. In `AnonymizeWindow` derive column, status and
  inspector tense from each file's actual result: **Will write / 7 changes pending** → **Written / 7 changed**.
  Label the action **Write files** with its count and destination, separate from navigating to the Log. Retain
  the overwrite confirmation; do not count failures or stale previews as success.
- **045:** Dates, replacements and output suffixes must be comparable before committing. At narrow widths fold Log
  into a tab until writing, stack original/replacement on two lines and expose full values and path on keyboard
  focus as well as hover. Keep the distinction between the generic Fields reference and this file's preview.
- **046:** In the saved `logs-{anonymize,digitize,scan}.txt`, `view.zoom_out` after layout reset returns
  `not_zoomable` on Log, Head and Evoked · Visual right respectively. See the tile types in §§2.4–2.6; the RPC
  error is not a screenshot. Anonymize and Digitize advertise View zoom; Scan does not list it there. Share a
  focused-view capability check for menu, palette and registry: route Head to camera zoom, support time zoom on
  evoked plots (UX-009), and omit or explain zoom on text-only tiles.

### UX-047 to UX-049 · Trusting the next point

![Digitize sample: 61/61 versus 94 in Order; a grey point clear of the cheek](ux-consistency/digitize-sample.png)

- **047:** This separate [sample scenario](../../../src/tests/workflows/mne-digitize/digitize-head.scenario.json)
  replaces the default montage. The inspector names `sample_audvis_raw.fif`, and 3 + 4 + 61 + 78 accounts for
  all 146 points. Order still describes `colin27_10…`. Refresh its generated instructions on montage, session and
  coil changes from the same snapshot as Next point. Verify both switching to 61 and returning to 94.
- **048:** Compare §2.6 LPA and FC6 rows. The cue “in front of the left ear” disappears, only the first two
  progress chips fit and the narrow list drops **Head X,Y,Z (mm)**. Wrap instructions before decorative whitespace,
  prioritize the active counter and retain **Shape (mm)** and **Montage (mm)** headers plus selected coordinates.
  Make the legend available in compact mode and let Order show the complete reference-check threshold (5 mm).
- **049:** The sample has the green nasion near the nose bridge, teal points around the scalp and a detached grey
  point on the viewer's left. The scenario records a known right-cheek outlier (Extra 64, 33 mm from MRI scalp);
  that distance was **not** remeasured here. “No check found anything” is not an MRI alignment guarantee. Name
  the checks actually run, distinguish surface distance from digitization checks and flag outliers by symbol/text,
  not just red numbers. Differentiate landmarks by shape or short labels. Require a frame-aware placement check
  before treating this illustration as alignment evidence; do not move the recorded point to tidy the figure.

### UX-050 to UX-053 · The catalog and its settings

- **050 (§2.7 narrow):** *Data & models* already meets the channel selector; opening Settings superimposes the
  two control groups in both themes. `LauncherCatalogFigure::draw_toolbar` lays them out from opposite ends.
  Measure their combined width including any query chip; wrap the action group or collapse filters into a named
  selector before hit areas intersect. Preserve category, channel and keyboard order on resize.
- **051 (§2.7 top):** `LauncherWindow::update_status` treats zero known updates as success and Settings similarly
  treats no newer launcher as current. Use **Not checked · Retry** without a catalog, **Nothing installed** for an
  empty installation, and **Up to date** only after verification. Distinguish the launcher itself from components.
- **052 (§2.7 wide and catalog):** The [manual](../../website/docs/manual/launcher.mdx) distinguishes unset
  (manually configured clients allowed), off and on. `read_settings` maps unset to a switch that looks off.
  Show all three policies explicitly, name the other badge **This window: may act** and put full application names
  first under **Remembered grants**. Preserve policy locks and Scan's session-only exceptions. This is a display
  ambiguity, not evidence of an unauthorized action.
- **053 (§2.7 top):** Keep suite branding but name the window/Help **MNE Launcher** like the manual, add rail Help
  and expose Settings via the platform menu and shortcut. Keep session commands only where their saved state is
  explained; do not invent a primary file just to fill the menu.

### UX-054 to UX-057 · Static review of the three pages

Evidence for these findings is the generated markup and sources in §2.8, **not** observed browser behaviour.

- **054:** `shell.html.in` lines 25–52 and `onFirstFrame`: scripted focus on `tabindex="-1"`, `outline: none`,
  unnamed canvas, plain divs for status, progress and reading notices. Name the canvas, provide keyboard re-entry
  and `:focus-visible`, announce status/errors and expose progress values. Reserve a strip for file activity rather
  than a fixed overlay 24 px above the bottom (overlap risk only; cf. UX-034). This does not by itself make the
  controls drawn inside the canvas accessible.
- **055:** WCAG sRGB relative luminance, lighter plus 0.05 divided by darker plus 0.05: `#e5484d` on `#f6f7f9`
  gives 3.65:1, on `#0b1220` 4.78:1; normal muted text gives 5.41:1 and 7.27:1. Use a darker light-theme error
  token reaching 4.5:1, retaining the explicit error text. These are opaque CSS pairs, not measurements of plots.
- **056:** `sdl_browser_services.js` handles read exceptions with `console.error` and an empty selection, and a
  rejected asynchronous write with `console.error`. `FS.syncfs` failures in the page warn only in the console.
  Return distinct cancelled/failed/completed results to the UI; show **Retry** or **Download a copy**, and warn
  when layouts cannot persist. Do not equate a virtual write with delivery to disk or a fallback download request
  with a confirmed save. No failure was induced.
- **057:** Align [Anonymize](../../website/docs/manual/anonymize.mdx) with Online, document the browser output
  location and label `.data` conditional in the [build guide](../../website/docs/development/wasm-buildguide.mdx).
  Local artifacts establish build scope, not availability of the published stable/nightly URLs.

### UX-058 and UX-059 · Shared menu and session paths

- **058:** [Close](../../../src/libs/mne/viz/app/application_frame.cpp) consults unsaved rows and dirty state
  (see UX-005). [Open Session](../../../src/libs/mne/viz/app/application.cpp) reads, applies, resets dirty and
  clears history; the shared `app.open` handler has no equivalent decision. Browse protects its own raw-open path;
  that is not the same command. Digitize points and Anonymize option edits mark sessions dirty. Guard replacement
  before applying it, including recents and drops that replace work. Cancel, failed save and failed open must retain
  the old session and Undo. This is a code-path finding, not an induced loss or a claim about every caller.
- **059:** See the menu matrix and §2.1–2.4 menu evidence. Add platform shortcut roles where actions apply; do not
  equate Save Raw Data with Save Session As, Close with Quit, or a filter with universal Find. Use native full screen
  where available and display its chord. Expose Settings from the application menu on macOS and the corresponding
  desktop menu elsewhere. Compare generated menus with the registry and manual, then exercise actual keys.

## 4. Proposed fix packages

These are proposed changes, not patches. Each ID has one lead package; reuse its shared behaviour in the
application packages. Check the target branch against these before states first, especially the later version
badge, catalog status and updated Anonymize options. Do not remove domain-specific recording safeguards or
coordinate-frame checks to make screens look alike.

### Shared frame first

| Package and owner | UX IDs | Smallest change and acceptance check |
|---|---|---|
| F1 · Session and consent (`viz/app`, `viz/workbench`) | 003, 005, 058 | Measure dialog content and give buttons explicit roles. Route replacing, closing and quitting dirty sessions through one decision. Longest grant fits at 1000 px; Escape, Cancel and failed save preserve state, and Return never accidentally discards or persists consent. |
| F2 · Notices (`WorkbenchShell`) | 034, 040 | Reserve a status region, expire progress by completion and group agent events. Repeat Inspect drops and Scan replay with four notices: zero intersections with data, axes, scroll bars or Stop; history remains reachable. |
| F3 · Commands and hosts (`viz/app`, Qt, SDL) | 001, 004, 016, 017, 018, 022, 031, 042, 046, 059 | Generate role, wording, order, shortcut and enabled reason from the same command description. Diff menus against palette and manual, exercise native app/Edit/Window/Help and Alt/F10, and verify Scan window quit leaves the service intact. |
| F4 · Responsive frame (`viz/workbench`) | 002, 010, 011, 019, 021, 028, 029, 032, 033, 036 | Share identity, help and keycaps, wrap instructional text, give active tiles and panels minimum usable sizes and tab overflow. At both widths preserve the active step, full chord and focused object; resize back and reopen without losing custom splits. |
| F5 · Scientific views and formatting (`viz`) | 006, 008, 013, 014, 015, 038 | Share quantity, channel, duration and coordinate formatting; give traces calibrated scales and baseline labels room. Compare the same sample epoch across Browse, Analyze, Inspect and Scan, including units, sign and zero; preserve stored values. |

### Application follow-ups

| Package and owner | UX IDs | Acceptance check after shared changes |
|---|---|---|
| S · Scan | 041, 043 | Replay both service journeys and the window preset. On recording from Welcome show a live monitor, filename, agent scope, marker names and Stop. Confirm start/stop chords separately. |
| Z · Anonymize | 044, 045 | A fresh batch, partial failure and retry show pending versus actually written per file. Read both date values and the destination before acting, without widening the window. |
| D · Digitize | 047, 048, 049 | Switch montage with Order open. Counts follow 94 → 61 → 94; retain cue, units, point identity and reference warning in narrow mode. Compare original head coordinates to the existing sample oracle and explain Extra 64. |
| L · Launcher | 050, 051, 052, 053 | Test no catalog, empty install, available update and installed views, with Settings open. Check disjoint hit areas, keyboard path to Settings/Help and explicit unset/off/on versus remembered and current grants. |
| A · Analyze | 023, 024, 025, 026, 027, 030 | Group workflow menus, bind inspector and session state to selection/results and calibrate plots. Select a transform after dSPM, compute labels, save and reopen. Verify peak time, hemisphere and label against the auditory oracle, not just the colour scale. |
| I · Inspect and Analyze manuals | 035, 037, 039 | Use one Library name, reconcile session/update actions and recapture focused T1 and visible BEM. Keep missing-transform and metadata examples distinct from verified placement. Inspect every replacement at publication width. |
| B · Browse | 007, 009, 012, 020 | Open raw data without unused companion tiles, verify rejection values including off, then measure and zoom an average or see the reason before invoking a command. |
| W · Browser shell, SDL bridge and manuals | 054, 055, 056, 057 | Check computed AA contrast and explicit delivery/error states first. In a later authorized browser run, check focus re-entry, announcement, local open, cancelled/failed/successful export, keyboard conflicts, resize and restored settings on each of the three pages. |

**Common review gate:** repeat the light/dark narrow/wide comparison before and during the task, including
keyboard-only navigation, visible focus, adequate hit areas, AA text contrast and no colour-only state. Verify
real macOS Qt/SDL and Windows/Linux menus separately. A static check, tile-only export or successful RPC is not a
substitute for the whole-window check. No release gate, requirement, changelog or source was changed here.
