#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# The documentation gate (T4.4): one script, run the same way locally and by
# the Site job of _reusable-browser-docs.yml on pull requests, staging and release tags.
#
#   1. API docs: Doxygen without warnings, registry == XML, committed pages
#      current (doc/build-api-docs.sh --check) and the @snippet contract.
#   2. Examples gallery: committed pages current; the figures and console output
#      of the examples' run (G11), generated on the fly, never committed.
#      The acquisition error page (manual/acq-errors.mdx) matches the StreamError
#      catalogue in src/libs/mne/acq/stream_error.cpp (T2.6).
#   3. Quality page matches doc/release/v<version>/*.json.
#   4. Screenshots: every manifest shot present and valid (validate_screenshots.py).
#   5. Static images: every image committed under doc/website/static is referenced
#      (check_static_images.py).
#   6. Docusaurus build: broken links, anchors and images fail it.
#   7. Version routing of the built site for the requested channel.
#
# Usage (from any directory):
#   doc/check-docs.sh --channel dev|stable [--screenshots <dir>] [--example-figures <dir>] [--skip-site]
#
#   --screenshots <dir>      generated PNGs (default: doc/website/static/img/manual/auto,
#                            produced by `cmake --build <build> --target doc-shots`)
#   --example-figures <dir>  results of scripts/doxy2mdx/run_examples.py --check, one directory
#                            per example (the `example-figures` artifact in CI); without it the
#                            built examples in out/Release/examples are run first
#   --skip-site              stop after step 5 (no Node.js needed)
#
# Exit codes: 0 all checks passed, 1 a check failed, 2 usage or setup error.

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$REPO_ROOT"

CHANNEL=""
SCREENSHOTS="doc/website/static/img/manual/auto"
EXAMPLE_FIGURES=""
GALLERY="doc/website/static/img/examples"
BUILD_SITE=true
while [ $# -gt 0 ]; do
  case "$1" in
    --channel) CHANNEL="${2:-}"; shift 2 ;;
    --screenshots) SCREENSHOTS="${2:-}"; shift 2 ;;
    --example-figures) EXAMPLE_FIGURES="${2:-}"; shift 2 ;;
    --skip-site) BUILD_SITE=false; shift ;;
    -h|--help) sed -n '5,32p' "$0"; exit 0 ;;
    *) echo "error: unknown argument '$1'" >&2; exit 2 ;;
  esac
done
case "$CHANNEL" in
  dev|stable) ;;
  *) echo "error: --channel dev|stable is required" >&2; exit 2 ;;
esac

step() { printf '\n== %s\n' "$1"; }

step "API docs (Doxygen, registry, generated pages)"
doc/build-api-docs.sh --check

step "Examples gallery"
if [ -z "$EXAMPLE_FIGURES" ]; then
  # Locally the gallery comes from the built examples, as in CI (G11)
  [ -d out/Release/examples ] || { echo "error: no built examples in out/Release/examples; build them or pass --example-figures" >&2; exit 2; }
  python3 scripts/doxy2mdx/run_examples.py --check --out "$GALLERY"
  EXAMPLE_FIGURES="$GALLERY"
fi
python3 scripts/doxy2mdx/generate_examples.py --check --require-figures --figures "$EXAMPLE_FIGURES"

step "Acquisition error catalogue page"
python3 scripts/doxy2mdx/generate_acq_errors.py --check

step "Doxygen @snippet contract"
MNE_REQUIRE_DOXYGEN=1 python3 -m unittest scripts/quality/tests/test_doxygen_snippets.py

step "Quality page"
python3 scripts/quality/render_quality_pages.py --check

step "Screenshots"
python3 scripts/quality/validate_screenshots.py --images "$SCREENSHOTS"

step "Static images"
python3 scripts/quality/check_static_images.py

if ! $BUILD_SITE; then
  echo "PASS: documentation checks (site build skipped)."
  exit 0
fi

# The site build reads the screenshots from the static directory.
if [ "$(cd "$SCREENSHOTS" && pwd)" != "$REPO_ROOT/doc/website/static/img/manual/auto" ]; then
  rm -rf doc/website/static/img/manual/auto
  mkdir -p doc/website/static/img/manual
  cp -R "$SCREENSHOTS" doc/website/static/img/manual/auto
fi

# The site lists the figures of the examples' run and serves them from the static directory.
python3 scripts/doxy2mdx/generate_examples.py --results-only --figures "$EXAMPLE_FIGURES"
if [ "$(cd "$EXAMPLE_FIGURES" && pwd)" != "$REPO_ROOT/$GALLERY" ]; then
  rm -rf "$GALLERY"
  mkdir -p "$(dirname "$GALLERY")"
  cp -R "$EXAMPLE_FIGURES" "$GALLERY"
fi

step "Docusaurus build ($CHANNEL)"
command -v npm >/dev/null 2>&1 || { echo "error: npm not found (Node.js 22)" >&2; exit 2; }
if [ "$CHANNEL" = dev ]; then
  export MNECPP_SITE_ENV=dev DOCUSAURUS_BASE_URL=/dev/
else
  export MNECPP_SITE_ENV=stable
fi
( cd doc/website && npm ci && node --stack-size=400 vendor/braces/test/depth.js \
    && node scripts/check-dependencies.mjs && node scripts/check-diagrams.mjs && npm run build )

step "Version routing"
python3 scripts/quality/check_website_build.py doc/website/build --channel "$CHANNEL"

echo "PASS: documentation checks ($CHANNEL)."
