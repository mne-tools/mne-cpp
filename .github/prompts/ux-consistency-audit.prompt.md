---
mode: agent
description: >
  Audit all MNE-CPP applications side by side for beauty and consistency: does
  every application follow the same layout model and the conventions of its
  platform, so that everything is where people expect it? The result is a ranked
  findings report with before/after targets and fix packages.
---

# Beauty and consistency audit of all applications

The applications must look and behave like one suite: MNE Browse, MNE Analyze, MNE Inspect, MNE Scan, MNE Anonymize, MNE
Digitize, MNE Launcher and their browser (WebAssembly) builds. A person who knows one should find their way in every
other, and a person who knows the platform should find everything where the platform puts it.

## Rules

- Follow [AGENTS.md](../../AGENTS.md). The audit changes no source; fixes come in a later package.
- Never write into `resources/data` or `~/mne_data`.
- Start applications with `MNE_CPP_SETTINGS_DIR=<temp>`, `MNE_CPP_UPDATE_CHECK=0` and `MNE_CPP_OPEN_URLS=0`, and stop
  every process you start.
- Take screenshots of every application in light and dark, in a narrow window (about 1000 × 700) and a wide one (about
  1600 × 1000), with no data, with the sample data, and in the middle of its main task. Use the window, `ui.screenshot`
  over `--control`, or the doc shots (`cmake --build <build> --target doc-shots`). Put the screenshots of the
  applications next to each other and compare them. Look at every one.

## The layout model (the reference)

- **Tools on the left:** the rail is the tool palette (Navigate, Zoom, Measure, Probe, …), icons only with tooltips
  that name the key. Help sits at the bottom.
- **Options on top:** the context bar under the top bar shows the options and live readouts of the active tool.
- **Panels on the right:** one dock holds every panel, including step panels, the Inspector and files. Panels are
  grouped in tabs, the groups are stacked, can be collapsed, dragged and resized, and the dock remembers its layout.
- **Steps in the top bar:** the stepper of the application's workflow.
- **Tiles in the middle:** they split and stack as tabs (drop compass), and Window › Arrange arranges them.
- **The status bar at the bottom:** file, position, filter, projectors, bad channels, agents, theme, alerts.

## Checklist

**Where people expect things (platform conventions):**
- macOS: the native menu bar with the application menu (About, Settings… ⌘,, Services, Hide, Quit ⌘Q), then File,
  Edit, View, Window and Help (with search).
- Windows and Linux: a visible menu bar, reachable with Alt.
- Standard shortcuts in every application: open, save, save as, close, undo, redo, cut/copy/paste, select all, find,
  zoom in/out/fit, full screen, settings, help (F1).
- Recent files, drag and drop of files onto the window, the Escape key, Enter in dialogs, Tab through every form.
- Unsaved work: asking before close, open and quit, with Save, Don't Save and Cancel.

**The same thing is the same everywhere:**
- An action has the same name, icon, shortcut, menu place and wording of its result in every application, and in
  the menu, the command palette, the panel, the manual and the command registry.
- Units, number formats, times (s or ms, decimals), coordinate frames and channel types are written alike everywhere.
- Empty states, progress, notices, warnings, errors (each with a hint), confirmations and disabled controls (each
  with a reason) have one style.
- Agent state (observe, may act, remembered) is shown in the same place.

**Beauty:**
- Spacing, alignment, typography (sizes, weights, monospace only for values), icon set and stroke, colours of the
  theme and of the application's accent, contrast in light and dark.
- Nothing clipped, truncated without a tooltip, overlapping or scrolling by itself. No content covered by floating
  controls. No double scroll bars.
- Figures have axes with units, readable labels and legends, and colour maps that suit their data (signed or not).

**Accessibility:** a visible focus everywhere, keyboard reachability, contrast of WCAG AA, controls of sufficient size,
no meaning carried by colour alone.

## Report

Write `doc/dev-notes/audits/ux-consistency-<YYYY-MM-DD>.md` with these sections:

1. **Setup:** commit, platform, how the screenshots were taken.
2. **Side-by-side comparison:** a matrix of application × checklist item (✓ / ✗ / n/a), with the screenshots.
3. **Findings:** a table `ID | Severity | Applications | Finding`, with IDs `UX-001` and up. Each finding gets a
   detail section with:
   - its screenshots;
   - what the reference or the platform expects;
   - the smallest change that makes the applications consistent, preferring changes in the shared frame
     (`src/libs/mne/viz`) to changes in one application.

   The severities:
   - **High:** something cannot be found or is misleading.
   - **Medium:** an inconsistency or a broken convention.
   - **Low:** polish.
4. **Proposed fix packages:** shared frame first, then per application.
