# `doxy2mdx` — Doxygen XML → Docusaurus MDX

Converts the XML emitted by `doc/Doxyfile` into one MDX page
per registered public class plus a sidebar fragment consumed by
`doc/website/sidebars.ts`.  Port of Skigen's `doc/doxygen2mdx.py`,
adapted for MNE-CPP's `mne::` and `mne::viz::` namespaces, Qt
`Q_SIGNALS:` / `Q_SLOTS:` sections, SPDX author headers, and
the existing `doc/api_registry.json`.

## Usage

```bash
python3 scripts/doxy2mdx/doxy2mdx.py \
    --xml-dir   doc/xml_out/xml \
    --out-dir   doc/website/docs/api \
    --registry  doc/api_registry.json \
    --generate-sidebars \
    [--classes mne::Info,mne::Forward] \
    [--sidebar-out doc/website/sidebars.api.generated.ts] \
    [--strict]
```

### Flags

| Flag | Purpose |
| --- | --- |
| `--xml-dir` | Doxygen XML output directory (must contain `index.xml`). |
| `--out-dir` | Target directory for MDX files; per-module sub-folders use `dir_slug`. |
| `--registry` | Path to `doc/api_registry.json`. |
| `--generate-sidebars` | Also write the Docusaurus sidebar fragment. |
| `--sidebar-out` | Override fragment path. Default: `<out-dir>/../../sidebars.api.generated.ts`. |
| `--classes` | Comma-separated qualified names to restrict to (smoke testing). |
| `--repo-root` | Repository root used for SPDX scraping. Defaults to the parent of the registry file. |
| `--strict` | Treat orphan / missing classes as a fatal error (CI gate). |

## Coverage policy

`doc/api_registry.json` is the single source of truth for public API
coverage:

* Every `class` entry with `documented: true` **must** appear in the
  Doxygen XML; otherwise the script logs a warning and (in `--strict`
  mode) exits non-zero.
* Every public class extracted from XML **must** have a registry entry,
  unless its namespace is on the built-in exclude list (`std::`,
  `Eigen::`, `boost::`, `Qt*::`, …) or the class lives under a
  `::detail::` / `internal` segment.
* The API sidebar keeps Overview first, then sorts libraries by their displayed
  labels and entries within each library by name, ignoring case. Registry
  `sidebar_position` values do not control this explicit sidebar.

## Running locally

```bash
doxygen doc/Doxyfile                       # emits doc/xml_out/xml/
python scripts/doxy2mdx/doxy2mdx.py \
    --xml-dir doc/xml_out/xml \
    --out-dir doc/website/docs/api \
    --registry doc/api_registry.json \
    --generate-sidebars
( cd doc/website && npm ci && npm run build )
```

## Running in CI

`.github/workflows/api-docs.yml` chains the same three
commands and additionally runs `python scripts/validate_api_registry.py`
to enforce the registry invariants — including the new
`validate_documented_flag` check.  Failure of any
step blocks merge.

## Implementation notes

* `class_slug("mne::Info")` → `fiff-info`.
* `module_for("mne::Info")` looks up the leaf name (`Info`),
  which is unique across the registry.
* `read_spdx_authors(path)` regex-scrapes the first 30 lines of the
  source file for `Name <email>` lines after an
  `SPDX-License-Identifier` marker.  Falls back to Doxygen `@author`
  blocks when no SPDX header is present (legacy files).
* `beautify_type` collapses `Eigen::Matrix<double,-1,-1,…>` →
  `Eigen::MatrixXd`, strips `class`/`struct`, drops `*_EXPORT` macro
  prefixes, and normalises `QSharedPointer< X >` spacing.
* Doxygen `@f[...]@f]` / `@f$...@f$` formulas pass through as `$$...$$`
  and `$...$` for the KaTeX plugin chain.
* Optional registry fields:
  * `guide` — emits a `:::tip[See also]` admonition linking to a
    user-guide page.
  * `python_equiv` / `python_url` — emits a `:::info[Python equivalent]`
    admonition cross-referencing MNE-Python.

## Example evidence fields

`scripts/validate_api_registry.py` enforces these per-class fields:

| Field | Meaning |
|---|---|
| `example` | Directory under `src/examples/` that `src/examples/CMakeLists.txt` adds as a CMake target. |
| `example_snippet` | List of `<example>/<file>#<region>`. Each region is marked `//! [<region>]` exactly twice in the example, and the class header references it with `@snippet <example>/<file> <region>`. Every `@snippet` in a header must be listed here. |
| `example_mode` | `run` (deterministic, runs under CTest) or `compile` (built only). Defaults to `compile`. |
| `required_data` | Datasets the example reads: `mne-cpp-test-data`, `MNE-sample-data`. |
| `example_exempt` / `example_exempt_reason` | Exemption for a class that has no meaningful console example; the reason is mandatory. |
| `screenshots` | Ids from `doc/website/screenshots/manifest.json` that show the class. |

`doxy2mdx.py` renders each `@snippet` listing as a `cpp` block titled with its
source file, after checking that the listing equals exactly one `//! [region]`
of that file. The only normalisation is removing the region's common
indentation. An empty listing (missing region or ambiguous file name), a
listing that matches no region, and a registry `example_snippet` that is not
rendered all abort generation. The `## Example` section links the full source
and lists the build target, mode, data and screenshots; it never copies code.

An example-eligible class (not exempted here or by the rules in
`scripts/quality/api_evidence_policy.json`) must have an `example` and at least
one `example_snippet`. Classes that do not yet are listed in the policy's
`example_debt`; that list and its `ceiling` may only shrink.

## Examples gallery

`generate_examples.py` writes one page per `src/examples/ex_*` under
`doc/website/docs/examples/<library>/`. Each `examples.entries` item of
`doc/api_registry.json` carries a unique human-readable `title` (the page title
and sidebar label; the program name appears as a tag) besides its `tasks`,
`modalities` and `level`.

Figures come from running the examples, on the fly (G11): nothing of a run is
committed. A program writes a figure with `mne::viz::FigureWriter::save(...)`,
which does nothing unless `MNE_CPP_FIGURE_DIR` is set. To build the gallery locally
after building the examples (sample data in `resources/data`):

```bash
python3 scripts/doxy2mdx/run_examples.py --check [ex_name ...]
python3 scripts/doxy2mdx/generate_examples.py
```

`run_examples.py` stores the PNGs and the console output (`output.txt`) under
`doc/website/static/img/examples/<name>/` (git-ignored); `--check` applies the
G11 rules (exit 0; every figure decodes, is at least 400 x 300, not of one
colour and captioned; every example outside
`scripts/quality/example_figures_policy.json` writes one). The committed page
only names the example in its `## Results` section (`<ExampleResults>`); the
generator lists the figures, captions and console output of the run in
`doc/website/src/data/example-results.json` (git-ignored), from which the page
and the explorer thumbnail are drawn. In CI the `Docs build` job
(`_reusable-browser-docs.yml`) runs the examples and uploads them as
`example-figures`; the `Site` job passes them to `doc/check-docs.sh
--example-figures`, which fails on an example that has to publish a figure and
has none. `scripts/quality/audit_example_figures.py --check` keeps the list of
examples without a figure from growing.

`--check` also checks where the figures place their data (T19.4, T19.6) with
`placement.py`: an example writes a placement record
(`NN_<name>.placement.json`, `mne::viz::FigurePlacement`) next to every figure
that places data in space, and declares in
`src/examples/<name>/expected_anatomy.json` what must hold for it - labels of
peak vertices, distances to the scalp, sides of the head, positions of
MNE-Python's results - each with its reason. The checker reads the subject's
FreeSurfer surfaces and annotations, the BEM surfaces, the head to MRI transform
and the channels of the recording itself. Warnings tagged
`[placement/<code>]` in the output fail the run unless the example lists the
code with a reason. `scripts/quality/tests/test_placement.py` shows that each
check fails on broken input.

`figure_review.py` compares the figures of a run with those of another (T19.7):
changed, new and removed figures (a pixel changed when a channel differs by more
than 16 of 255; a figure when more than 0.001 % of its pixels changed) and the
placement records whose contents differ. It writes before | after | difference
images, `index.html`, `summary.md` and `review.json`:

```bash
python3 scripts/doxy2mdx/figure_review.py compare BEFORE AFTER --out REVIEW
```

On a pull request the `FigureReview` job of `_reusable-browser-docs.yml`
compares with the newest `example-figures` artifact of the base branch, for a
pull request into `main` of the latest release (`figure_review.py baseline`), uploads the review as `figure-review`, and fails
until the box of the [figure review checklist](../../doc/dev-notes/figure-review-checklist.md)
is ticked in the pull request description (`figure_review.py check`). The release
notes link the review of the release pull request (`figure_review.py release-notes`
in `main.yml`).

## Acquisition error page

`generate_acq_errors.py` writes `doc/website/docs/manual/acq-errors.mdx` from the
`StreamError` catalogue (`kCatalogue` in `src/libs/mne/acq/stream_error.cpp`, values
and causes from `StreamErrorCode` in `stream_error.h`): one heading per code whose id
is the part of its `docAnchor` after `#`, so `acq-errors#timeout` resolves to
`https://mne-cpp.github.io/docs/manual/acq-errors#timeout`. Run it after
changing the catalogue; `doc/check-docs.sh` runs it with `--check`, which fails
when the committed page differs:

```bash
python3 scripts/doxy2mdx/generate_acq_errors.py [--check]
```
