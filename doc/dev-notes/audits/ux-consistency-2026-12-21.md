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

(filled in per application)

## 3. Findings

(filled in per application)

## 4. Proposed fix packages

(at the end)
