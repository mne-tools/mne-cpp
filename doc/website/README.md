# MNE-CPP user manual (Docusaurus)

This folder hosts the static documentation site that ships with MNE-CPP.

## Quick start

```bash
npm install        # one-time
make screenshots   # regenerate auto PNGs (see below)
make start         # local dev server (http://localhost:3000)
make build         # production build under build/
```

## Dependency advisories

Dependabot alerts on this `package-lock.json` are fixed by bumping the
offending package within the range its dependent accepts (`npm update <pkg>`),
or with an npm `override` when the dependent pins an older release. Check the
result with `npm audit` and a site build.

Two advisories have no fixed release yet (both published 18 Sep 2026); they
are reached only through Docusaurus' own tooling, never from the published
site:

- **`braces` <= 3.0.3 / GHSA-vfj7-8cjw-p6xm** - stack exhaustion on deeply
  nested brace patterns. Reached through `@docusaurus/utils -> micromatch`
  and `chokidar`, which match the repository's own file globs at build time.
  No attacker-supplied pattern reaches them.
- **`http-cache-semantics` <= 4.2.0 / GHSA-ch52-4w7c-c8xp** - a shared HTTP
  cache can serve one user's response to another. Reached only through
  `@docusaurus/core -> update-notifier -> got`, the CLI's "new version
  available" check, which caches nothing across users.

Re-check both when a patched release appears; until then they stay open with
this rationale rather than being force-resolved.

## Auto-generated screenshots

Every manual page references images under `/img/manual/auto/...`. Those PNGs
are **not** versioned: they are produced on every docs build by the
`mne_doc_shots` tool from a single source of truth:

- Manifest: [`screenshots/manifest.json`](screenshots/manifest.json)
- Output:   `static/img/manual/auto/` (ignored by git)
- Tool:     `doc/tools/doc_shots/` → `mne_doc_shots`
- CMake:    `cmake --build <build_dir> --target doc-shots`
- Wrapper:  `make screenshots` (or `make screenshots-force`)

To add or change a manual screenshot:

1. Edit `screenshots/manifest.json` (add a new `id`, set the `kind` and
   `setup`).
2. Reference the image from the mdx page as
   `![alt](/img/manual/auto/<id>.png)`.
3. Run `make screenshots`.

No PNG should ever be checked into `static/img/manual/auto/`.

## Real-app screenshot kinds

Some manifest entries use a shot `kind` that constructs the full application
`MainWindow` under the offscreen QPA and grabs it. Shared plumbing lives in
[`doc/tools/doc_shots/shot_app_common.{h,cpp}`](../tools/doc_shots/) —
it forces every `QRhiWidget` descendant onto the Null backend (so the grab
works on headless macOS/CI without Metal).

Captures are deterministic ([`shot_capture.{h,cpp}`](../tools/doc_shots/)):
offscreen platform, device pixel ratio 1, 96 DPI, `en_US` locale, Fusion
style with its light palette, the bundled DejaVu Sans 2.35 at 13 px
(`doc/tools/doc_shots/fonts/`, Bitstream Vera licence), no cursor blink or
UI animations. Each shot waits until no thread-pool job is running and
the window has rendered identically for 300 ms (at most 15 s), then must be
exactly the declared `size`. A window that cannot shrink to that size fails
and names the widgets whose minimum size prevents it, so pick a `size` the
window can actually take. A failed shot exits non-zero and leaves no PNG
behind. Every run prints the capture environment, so two differing images
can be traced to their environment.

`mne_analyze_window` draws the MNE Analyze window offscreen through the software renderer of `mne_viz`, after
the commands of its `setup`:

| Key       | Type / values                                   | Effect |
|-----------|-------------------------------------------------|--------|
| `dark`    | bool                                            | Dark instead of Light. |
| `tile`    | tile id (`brain`, `inspect`, `mri`, `evoked`, `files`, `raw`) | Draws that tile alone; the whole window without it. |
| `actions` | array of `{"run": "<command>", "params": {...}}`, `{"chrome": "<command>"}`, `{"trigger": "<command>"}`, `{"wait_s": s}`, `{"wait_for": "estimate"}` | Registry commands (a `file` in `{tmp}/` goes to a temporary folder, another relative one is resolved against the repository), commands of the window's chrome such as `rail.cookbook` or `step.anatomy`, controls of the frame as a click on them such as `arrange.open` (the layout popover), waits. |

The `mne-analyze/*` entries in `screenshots/manifest.json` use it.

`mne_scan_window` draws the MNE Scan window on an acquisition service it starts (see
`doc/tools/doc_shots/shot_mne_scan_window.h`).

MNE Analyze exposes its window through the static library `mne_analyze_app`.

## Documentation gate (local and CI)

`doc/check-docs.sh --channel dev|stable` runs every documentation check in
order: API docs without Doxygen warnings and with current generated pages,
the `@snippet` contract, the quality page, the screenshots, the images
committed under `static/` (one that nothing references fails
`scripts/quality/check_static_images.py`), the Docusaurus build (broken links,
anchors and images fail it) and the version routing.
`--skip-site` stops before the Node.js build. It needs Doxygen 1.16.1 and the
screenshots (`cmake --build <build_dir> --target doc-shots`).

In CI, [`_reusable-browser-docs.yml`](../../.github/workflows/_reusable-browser-docs.yml)
renders the screenshots in its `NativeBuild` job, then runs the same script in its
`Site` job, on pull requests, `staging` and release tags. It uploads the
screenshots (`doc-screenshots`), the built site (`website-<channel>`) and the
Doxygen warning log. The `Website` jobs of the CI pipeline of `staging`
(`_reusable-ci.yml`) and of the tag release (`main.yml`) only deploy that checked
build. For a local site build without screenshots set
`MNECPP_ALLOW_MISSING_SCREENSHOTS=1`.
