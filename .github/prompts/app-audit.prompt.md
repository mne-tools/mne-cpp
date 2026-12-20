---
mode: agent
description: >
  Audit one MNE-CPP application systematically through its user interface: every
  menu entry, control and option is exercised as a person would, every number is
  compared with MNE-Python, every figure is looked at. The result is a ranked
  findings report with proposed fix packages; nothing is fixed during the audit.
---

# Application audit (function, science, usability)

Run this prompt with the application to audit, e.g. *"Audit MNE Browse"*. Applications: MNE Browse (`mne_browse`), MNE
Analyze (`mne_analyze`), MNE Inspect (`mne_inspect`), MNE Scan (`mne_scan`), MNE Anonymize (`mne_anonymize_gui`), MNE
Digitize (`mne_digitize`), MNE Launcher (`mne_launcher_gui`), and the browser (WebAssembly) builds.

The standard is the highest: scientifically correct, fully functional, usable and beautiful. Scientific correctness
comes first (decision D45 in [v3.0.0-requirements.md](../../doc/dev-notes/v3.0.0-requirements.md)).

## Rules

- Follow [AGENTS.md](../../AGENTS.md). The audit is read-only: build in a worktree of its own, change no source, fix
  nothing. A fix belongs to a later fix package.
- Never write into `resources/data` or `~/mne_data`. Work on copies in a temporary folder.
- Start every application with its own settings and without side effects on the desktop:
  `MNE_CPP_SETTINGS_DIR=<temp>`, `MNE_CPP_UPDATE_CHECK=0`, `MNE_CPP_OPEN_URLS=0`. Stop every process you start.
- Be resource-aware: `nice -n 15`, `-j3`, real windows are fine.

## How to drive the application

1. **As a person:** open the window with `--control` and use it as a scientist would, along the application's main
   tasks (for MNE Browse: open, bad channels, filter, events, SSP, average, covariance, save). Try every menu entry,
   every button, field, slider, check box, tab, tool, shortcut, drag and drop, the wheel, resizing, undocking,
   maximising, light and dark, narrow and wide windows.
2. **Over the control channel** for what is tedious by hand: `ui.inspect`, `ui.screenshot`, `ui.controls.list`,
   `ui.controls.set`, `ui.wheel`, `ui.invoke` and the application's commands (`<app> --registry-json` lists them).
3. **The UI effect sweep** `scripts/quality/ui_effect_sweep.py` changes every control and flags controls without a
   visible effect or a stated reason. Run it, then judge each flag yourself.

After every action check: did something visible happen? Is it the right thing? Is the state consistent everywhere it is
shown (tile, inspector, status bar, menus)? Can it be undone? Did the application log a warning?

## Scientific checks

- Compare every number the application computes with MNE-Python of the pinned reference environment
  (`scripts/parity`; the version is in the requirements). Write the comparison scripts down so they can become
  regression tests. State the tolerance of each comparison.
- Check where results land, not only matrices: peak vertex, label, hemisphere, MRI position, the coordinate frame
  (device, head, MRI) of every position. Auditory responses belong on the superior temporal gyrus, visual ones on the
  calcarine cortex, sensors over the helmet region of the scalp.
- Files the application writes must be read by MNE-Python identically, and files MNE-Python writes must be read by the
  application identically (round trip in both directions).
- Look at every figure you produce and say what you saw. Treat a placement warning as an error.
- MNE-CPP never implements a known MNE-Python bug: report the correct behaviour and note the MNE-Python bug.

## Robustness

- Unexpected input: missing, empty, damaged and huge files, files of other programs, wrong parameters, cancelled
  dialogs, a second instance, a closed window during a computation.
- Data safety: nothing is overwritten without confirmation, nothing unsaved is lost without asking, a failed open keeps
  the current session.
- Performance: frame times while scrolling and dragging, memory for the sample data, long computations in the
  background with progress and cancel.
- Crashes: check `~/Library/Logs/DiagnosticReports` (macOS) after every session; a crash is always Critical.

## Report

Write `doc/dev-notes/audits/<application>-<YYYY-MM-DD>.md` with these sections:

1. **Setup:** commit, binaries, platform, data, how the application was driven, where the screenshots are.
2. **Executive summary:** what is right, what is not, the counts.
3. **Verified correct:** each with its tolerance against MNE-Python. These become regression tests.
4. **Findings:** a table `ID | Severity | Area | Finding (one line)` with IDs `<APP>-001` and up, then one detail
   section per finding: steps to reproduce, expected, actual, evidence (numbers, screenshot), the code location if
   known.
   - **Critical:** wrong science, data loss, crash, privacy leak.
   - **High:** a broken function, or a result that misleads.
   - **Medium:** usability or consistency.
   - **Low:** polish.
5. **Missing functions:** what MNE-C, earlier MNE-CPP versions, MNE-Python or mne-qt-browser offer and the
   application lacks.
6. **Proposed fix packages:** a table `Package | Scope | Findings`. Order the packages so that critical findings and
   shared code (libraries, the shared frame) come first.
7. **Counts** per severity.
