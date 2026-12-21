# Beauty and consistency audit of all applications (21 December 2026)

Audit of MNE Browse, MNE Analyze, MNE Inspect, MNE Scan, MNE Anonymize, MNE Digitize, MNE Launcher and their browser
builds against the layout model and the checklist of
[ux-consistency-audit.prompt.md](../../../.github/prompts/ux-consistency-audit.prompt.md). The audit changes no source.

> Status: in progress. The report is committed after every application.

## 1. Setup

- Commit `0821dd34fd` (staging, "MAINT: generated pages and reports after MNE Scan's agent rights (D67)").
- macOS 27.2.1 (arm64, Apple Silicon, Retina 2560 × 1664), system language German.
- Build: `build/developer-dynamic` of the worktree, Release, `CCACHE_DISABLE=1`, both backends (`BUILD_VIZ_SDL=ON`,
  Qt 6 dynamic, SDL 3 of Homebrew) as the `developer-dynamic` preset, `nice -n 15`, `-j3`.
- Every application ran with `MNE_CPP_SETTINGS_DIR=<fresh folder>`, `MNE_CPP_UPDATE_CHECK=0`, `MNE_CPP_OPEN_URLS=0`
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

## 2. Side-by-side comparison

Legend: ✓ follows the reference, ✗ does not (the finding in brackets), ~ partly, n/a does not apply, ? not yet audited.

(The matrix is completed once every application is audited.)

### 2.1 MNE Browse

| | Light | Dark |
|---|---|---|
| Sample data, wide | ![](ux-consistency/browse-sample-wide-light.png) | |
| Average step (task), wide | | ![](ux-consistency/browse-task-wide-dark.png) |
| No data and sample data, narrow | ![](ux-consistency/browse-empty-narrow-light.png) | ![](ux-consistency/browse-sample-narrow-light.png) |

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

## 3. Findings

| ID | Severity | Applications | Finding |
|---|---|---|---|
| UX-001 | High | all (Qt window on macOS) | The native macOS menus of the default Qt window miss About and Check for Updates in the application menu, Cut/Copy/Paste/Select All in Edit, Minimize/Zoom/Bring All to Front in Window, and use F1 instead of ⌘? for Help; the SDL window has all of them and the manual documents them. |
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

## 4. Proposed fix packages

(at the end)
