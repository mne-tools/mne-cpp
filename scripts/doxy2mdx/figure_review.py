#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Compare the gallery figures of a run with a baseline and write the before/after review (T19.7).
"""Compare the gallery figures of a run with a baseline and write the before/after review (T19.7).

The figures are those ``run_examples.py`` writes, one directory per example
(``<example>/NN_<name>.png`` with its placement record
``NN_<name>.placement.json``). ``compare`` decodes every pair of figures and
counts the pixels where a channel differs by more than ``--level`` (of 255,
default 16: below that are rounding and antialiasing); a figure whose share of
such pixels exceeds ``--share`` (default 0.00001, ten pixels of a megapixel
figure: the figures of one runner image are reproducible to the byte, and a
moved marker of a few pixels must show) is changed. Figures that are new or gone, and placement
records whose contents differ, are reported as well.

For every changed figure the review holds a side-by-side image, before | after
| difference (the after image greyed, the changed pixels red); new and removed
figures are copied. ``index.html`` shows them all, ``summary.md`` is the
Markdown for ``$GITHUB_STEP_SUMMARY`` (with the placement record diffs) and
``review.json`` the result for scripts.

When figures changed on a pull request, the review checklist
(``doc/dev-notes/figure-review-checklist.md``) has to be ticked in the pull
request description: ``check`` exits 1 when the review is needed and the box
"I reviewed the changed gallery figures ... figure review checklist" of the
pull request template is not ticked.

``baseline`` finds the newest ``example-figures`` artifact of a branch (or a
release tag) whose NativeBuild job (``_reusable-browser-docs.yml``) succeeded
(to download with ``gh run download``), and
``release-notes`` writes the section of the release notes that links the
figure review of the release pull request (staging into main).

Usage
-----
    python3 scripts/doxy2mdx/figure_review.py compare BASELINE CURRENT --out REVIEW
    python3 scripts/doxy2mdx/figure_review.py check REVIEW/review.json --pr-body body.md
    python3 scripts/doxy2mdx/figure_review.py baseline --repo mne-tools/mne-cpp --branch staging
    python3 scripts/doxy2mdx/figure_review.py release-notes --repo mne-tools/mne-cpp --sha <tagged commit>
"""

from __future__ import annotations

import argparse
import difflib
import html
import json
import re
import shutil
import struct
import subprocess
import sys
import zlib
from dataclasses import asdict, dataclass, field
from pathlib import Path
from typing import Any, Callable, Iterable

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "quality"))

import placement  # noqa: E402
import validate_screenshots  # noqa: E402

CHANGED_LEVEL = 16
CHANGED_SHARE = 0.00001
GAP = 8
# Up to MARK_LIMIT changed pixels are drawn as squares of 2 * MARK_RADIUS + 1 pixels in the difference image
MARK_RADIUS = 3
MARK_LIMIT = 10000
CHECKLIST = "doc/dev-notes/figure-review-checklist.md"
# The box of the pull request template, ticked
TICKED = re.compile(r"^\s*[-*]\s*\[[xX]\]\s.*figure review checklist", re.IGNORECASE | re.MULTILINE)
FIGURES_ARTIFACT = "example-figures"
REVIEW_ARTIFACT = "figure-review"
FIGURES_JOB = "NativeBuild"
RELEASE_HEAD = "staging"


@dataclass
class Rgb:
    """An opaque 8-bit RGB image."""

    width: int
    height: int
    pixels: bytes = field(repr=False)


@dataclass
class FigureResult:
    """One figure of the review."""

    figure: str
    status: str
    share: float = 0.0
    before: list[int] | None = None
    after: list[int] | None = None
    image: str | None = None


@dataclass
class Review:
    """The result of a comparison."""

    baseline: str
    current: str
    level: int
    share: float
    figures: list[FigureResult] = field(default_factory=list)
    placement: dict[str, str] = field(default_factory=dict)
    unchanged: int = 0

    def of(self, status: str) -> list[FigureResult]:
        return [f for f in self.figures if f.status == status]

    @property
    def needs_review(self) -> bool:
        return bool(self.figures or self.placement)


# ---------------------------------------------------------------------------
# Images
# ---------------------------------------------------------------------------

def read_rgb(path: Path) -> Rgb:
    """Decode a PNG to opaque RGB, compositing transparency over white."""
    image = validate_screenshots.decode_png(path.read_bytes())
    data = image.pixels
    if image.channels == 3:
        return Rgb(image.width, image.height, data)
    if image.channels == 1:
        return Rgb(image.width, image.height, bytes(v for v in data for _ in range(3)))
    colour = image.channels - 1
    alpha = data[colour::image.channels]
    planes = []
    for c in range(3):
        plane = data[min(c, colour - 1)::image.channels]
        planes.append(bytes((v * a + 255 * (255 - a) + 127) // 255 for v, a in zip(plane, alpha)))
    out = bytearray(image.width * image.height * 3)
    for c in range(3):
        out[c::3] = planes[c]
    return Rgb(image.width, image.height, bytes(out))


def write_png(path: Path, image: Rgb) -> None:
    """Write an 8-bit RGB PNG."""
    stride = image.width * 3
    raw = b"".join(b"\x00" + image.pixels[y * stride:(y + 1) * stride] for y in range(image.height))

    def chunk(kind: bytes, payload: bytes) -> bytes:
        return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload))

    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(validate_screenshots.PNG_SIGNATURE + chunk(b"IHDR", struct.pack(">IIBBBBB", image.width, image.height, 8, 2, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


def changed_mask(before: Rgb, after: Rgb, level: int) -> bytes:
    """Per pixel 1 where a channel differs by more than level, else 0; images of one size."""
    table = bytes(int(v > level) for v in range(256))
    diff = bytes(abs(a - b) for a, b in zip(before.pixels, after.pixels)).translate(table)
    bits = int.from_bytes(diff[0::3], "big") | int.from_bytes(diff[1::3], "big") | int.from_bytes(diff[2::3], "big")
    return bits.to_bytes(before.width * before.height, "big")


def dilated(mask: bytes, width: int, height: int, radius: int = MARK_RADIUS, limit: int = MARK_LIMIT) -> bytes:
    """A few changed pixels grown to squares of 2 * radius + 1 pixels, so that they show in the difference image."""
    changed = [i for i, m in enumerate(mask) if m]
    if not changed or len(changed) > limit:
        return mask
    out = bytearray(mask)
    for i in changed:
        y, x = divmod(i, width)
        for yy in range(max(0, y - radius), min(height, y + radius + 1)):
            out[yy * width + max(0, x - radius):yy * width + min(width, x + radius + 1)] = b"\x01" * (min(width, x + radius + 1) - max(0, x - radius))
    return bytes(out)


def difference_image(after: Rgb, mask: bytes) -> Rgb:
    """The after image greyed and lightened, with the changed pixels in red (a few of them enlarged)."""
    mask = dilated(mask, after.width, after.height)
    r, g, b = after.pixels[0::3], after.pixels[1::3], after.pixels[2::3]
    grey = bytes(176 + ((77 * x + 150 * y + 29 * z) >> 8) * 79 // 255 for x, y, z in zip(r, g, b))
    out = bytearray(len(after.pixels))
    out[0::3] = bytes(255 if m else v for v, m in zip(grey, mask))
    out[1::3] = bytes(0 if m else v for v, m in zip(grey, mask))
    out[2::3] = bytes(0 if m else v for v, m in zip(grey, mask))
    return Rgb(after.width, after.height, bytes(out))


def side_by_side(images: list[Rgb]) -> Rgb:
    """The images next to each other on white, GAP pixels apart, aligned at the top."""
    width = sum(i.width for i in images) + GAP * (len(images) - 1)
    height = max(i.height for i in images)
    out = bytearray(b"\xff" * (width * height * 3))
    x0 = 0
    for image in images:
        for y in range(image.height):
            start = (y * width + x0) * 3
            out[start:start + image.width * 3] = image.pixels[y * image.width * 3:(y + 1) * image.width * 3]
        x0 += image.width + GAP
    return Rgb(width, height, bytes(out))


def compare_figure(before: Rgb, after: Rgb, level: int) -> tuple[float, Rgb]:
    """The share of changed pixels and the difference image; images of another size differ everywhere."""
    if (before.width, before.height) != (after.width, after.height):
        return 1.0, Rgb(after.width, after.height, bytes([255, 0, 0]) * (after.width * after.height))
    mask = changed_mask(before, after, level)
    return mask.count(1) / (after.width * after.height), difference_image(after, mask)


# ---------------------------------------------------------------------------
# Comparison
# ---------------------------------------------------------------------------

def files(root: Path, suffix: str) -> dict[str, Path]:
    """The files <example>/<name><suffix> of a figure directory, by their relative path."""
    if not root.is_dir():
        return {}
    return {p.relative_to(root).as_posix(): p for p in sorted(root.glob(f"*/*{suffix}")) if p.is_file()}


def placement_diff(before: Path | None, after: Path | None, name: str) -> str | None:
    """A unified diff of two placement records (normalised JSON), or None when their contents are equal."""

    def lines(path: Path | None) -> list[str]:
        if path is None:
            return []
        try:
            return json.dumps(json.loads(path.read_text(encoding="utf-8")), indent=2, sort_keys=True).splitlines(keepends=True)
        except (OSError, ValueError) as error:
            return [f"<unreadable: {error}>\n"]

    a, b = lines(before), lines(after)
    if a == b:
        return None
    return "".join(difflib.unified_diff(a, b, f"before/{name}", f"after/{name}"))


def compare(baseline: Path, current: Path, out: Path, level: int = CHANGED_LEVEL, share: float = CHANGED_SHARE) -> Review:
    """Compare the figures and placement records of two runs and write the review into out."""
    review = Review(str(baseline), str(current), level, share)
    shutil.rmtree(out, ignore_errors=True)
    (out / "figures").mkdir(parents=True)
    old, new = files(baseline, ".png"), files(current, ".png")
    for name in sorted(old.keys() | new.keys()):
        image = Path("figures") / name
        if name not in old:
            after = read_rgb(new[name])
            write_png(out / image, after)
            review.figures.append(FigureResult(name, "new", 1.0, None, [after.width, after.height], image.as_posix()))
            continue
        if name not in new:
            before = read_rgb(old[name])
            write_png(out / image, before)
            review.figures.append(FigureResult(name, "removed", 1.0, [before.width, before.height], None, image.as_posix()))
            continue
        if old[name].read_bytes() == new[name].read_bytes():
            review.unchanged += 1
            continue
        before, after = read_rgb(old[name]), read_rgb(new[name])
        changed, difference = compare_figure(before, after, level)
        if changed <= share:
            review.unchanged += 1
            continue
        write_png(out / image, side_by_side([before, after, difference]))
        review.figures.append(FigureResult(name, "changed", changed, [before.width, before.height], [after.width, after.height], image.as_posix()))
    old_records, new_records = files(baseline, placement.RECORD_SUFFIX), files(current, placement.RECORD_SUFFIX)
    for name in sorted(old_records.keys() | new_records.keys()):
        diff = placement_diff(old_records.get(name), new_records.get(name), name)
        if diff is not None:
            review.placement[name] = diff
    (out / "review.json").write_text(json.dumps(asdict(review) | {"needs_review": review.needs_review}, indent=2) + "\n", encoding="utf-8")
    (out / "index.html").write_text(render_html(review), encoding="utf-8")
    (out / "summary.md").write_text(render_markdown(review), encoding="utf-8")
    return review


# ---------------------------------------------------------------------------
# Reports
# ---------------------------------------------------------------------------

def _counts(review: Review) -> str:
    return (f"{len(review.of('changed'))} changed, {len(review.of('new'))} new, {len(review.of('removed'))} removed, "
            f"{review.unchanged} unchanged figure(s); {len(review.placement)} placement record(s) differ")


def render_html(review: Review) -> str:
    """The review as a page: the side-by-side images, new and removed figures, and the placement record diffs."""
    e = html.escape
    parts = ["<!DOCTYPE html>", "<html><head><meta charset=\"utf-8\"><title>Figure review</title>",
             "<style>body{font-family:sans-serif;margin:2em}img{max-width:100%;border:1px solid #ccc}"
             "pre{background:#f6f8fa;padding:1em;overflow:auto}h3{margin-top:2em}</style></head><body>",
             "<h1>Figure review</h1>",
             f"<p>Baseline <code>{e(review.baseline)}</code>, this run <code>{e(review.current)}</code>. A pixel changed when a "
             f"channel differs by more than {review.level} of 255; a figure changed when more than {100 * review.share:.3f} % of its "
             "pixels changed.</p>",
             f"<p>{e(_counts(review))}.</p>",
             f"<p>Review every figure with the checklist <code>{CHECKLIST}</code>.</p>"]
    titles = {"changed": "Changed figures: before | after | difference (changed pixels in red)", "new": "New figures", "removed": "Removed figures"}
    for status, title in titles.items():
        figures = review.of(status)
        if not figures:
            continue
        parts.append(f"<h2>{e(title)}</h2>")
        for figure in figures:
            detail = f" ({100 * figure.share:.3f} % of the pixels changed)" if status == "changed" else ""
            parts.append(f"<h3>{e(figure.figure)}{e(detail)}</h3>")
            parts.append(f"<a href=\"{e(figure.image or '')}\"><img src=\"{e(figure.image or '')}\" alt=\"{e(figure.figure)}\"></a>")
            record = figure.figure.removesuffix(".png") + placement.RECORD_SUFFIX
            if record in review.placement:
                parts.append(f"<pre>{e(review.placement[record])}</pre>")
    shown = {f.figure.removesuffix(".png") + placement.RECORD_SUFFIX for f in review.figures}
    others = {k: v for k, v in review.placement.items() if k not in shown}
    if others:
        parts.append("<h2>Placement records that differ</h2>")
        for name, diff in others.items():
            parts.append(f"<h3>{e(name)}</h3><pre>{e(diff)}</pre>")
    if not review.needs_review:
        parts.append("<p>No figure and no placement record changed.</p>")
    parts.append("</body></html>")
    return "\n".join(parts) + "\n"


def render_markdown(review: Review) -> str:
    """The review for $GITHUB_STEP_SUMMARY."""
    lines = ["## Figure review", "", f"{_counts(review)}.", ""]
    if review.figures:
        lines += ["| Figure | Status | Changed pixels |", "|---|---|---|"]
        lines += [f"| `{f.figure}` | {f.status} | {100 * f.share:.3f} % |" for f in review.figures]
        lines.append("")
    for name, diff in review.placement.items():
        lines += [f"<details><summary>Placement record <code>{html.escape(name)}</code></summary>", "", "```diff", diff.rstrip("\n"), "```", "",
                  "</details>", ""]
    if review.needs_review:
        lines += [f"The gallery changed: look at every figure of the review and tick the "
                  f"[figure review checklist]({CHECKLIST}) in the pull request description before merging.", ""]
    return "\n".join(lines)


def checklist_ticked(body: str) -> bool:
    """Whether the pull request description ticks the figure review box of the template."""
    return bool(TICKED.search(body or ""))


# ---------------------------------------------------------------------------
# Artifacts of other runs (GitHub REST through gh)
# ---------------------------------------------------------------------------

def gh_json(path: str) -> Any:
    done = subprocess.run(["gh", "api", "-H", "Accept: application/vnd.github+json", path], check=True, capture_output=True, text=True)
    return json.loads(done.stdout)


def gh_jobs(repo: str, run_id: int) -> list[tuple[str, str | None]]:
    """Name and conclusion of the jobs of a run's latest attempt."""
    done = subprocess.run(["gh", "api", "--paginate", f"repos/{repo}/actions/runs/{run_id}/jobs?filter=latest&per_page=100",
                           "--jq", ".jobs[] | [.name, .conclusion] | @json"], check=True, capture_output=True, text=True)
    return [tuple(json.loads(line)) for line in done.stdout.splitlines() if line.strip()]


def own_branch_artifacts(artifacts: Iterable[dict[str, Any]], branch: str) -> list[dict[str, Any]]:
    """The unexpired artifacts of runs on a branch of the repository itself (not of a fork's branch of that name), newest first."""
    selected = [a for a in artifacts if not a.get("expired") and (a.get("workflow_run") or {}).get("head_branch") == branch
                and a["workflow_run"].get("head_repository_id") == a["workflow_run"].get("repository_id")]
    return sorted(selected, key=lambda a: a.get("created_at", ""), reverse=True)


def choose_baseline(artifacts: Iterable[dict[str, Any]], branch: str, jobs: Callable[[int], list[tuple[str, str | None]]],
                    tries: int = 20) -> dict[str, Any] | None:
    """The newest figures artifact of the branch whose NativeBuild job succeeded (the artifact is uploaded even when it fails)."""
    for artifact in own_branch_artifacts(artifacts, branch)[:tries]:
        if any(name.split(" / ")[-1] == FIGURES_JOB and conclusion == "success" for name, conclusion in jobs(artifact["workflow_run"]["id"])):
            return artifact
    return None


def release_notes(artifacts: Iterable[dict[str, Any]], repo: str, is_ancestor: Callable[[str], bool]) -> str:
    """The release notes section linking the figure review of the release pull request (head staging) the release contains."""
    lines = ["### Reviewed figures", ""]
    for artifact in own_branch_artifacts(artifacts, RELEASE_HEAD):
        run = artifact["workflow_run"]
        if is_ancestor(run["head_sha"]):
            url = f"https://github.com/{repo}/actions/runs/{run['id']}/artifacts/{artifact['id']}"
            lines.append(f"The gallery figures of this release were reviewed against those of the previous release with the "
                         f"[figure review checklist](https://github.com/{repo}/blob/main/{CHECKLIST}): "
                         f"[before | after | difference]({url}) (`{REVIEW_ARTIFACT}` of the release pull request, run {run['id']}, "
                         f"commit {run['head_sha'][:10]}).")
            return "\n".join(lines) + "\n"
    lines.append(f"No figure review of the release pull request was found (not run, or its `{REVIEW_ARTIFACT}` artifact expired); "
                 f"the figures were reviewed per pull request with the [figure review checklist](https://github.com/{repo}/blob/main/{CHECKLIST}).")
    return "\n".join(lines) + "\n"


def list_artifacts(repo: str, name: str) -> list[dict[str, Any]]:
    return gh_json(f"repos/{repo}/actions/artifacts?name={name}&per_page=100").get("artifacts", [])


# ---------------------------------------------------------------------------
# Command line
# ---------------------------------------------------------------------------

def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    cmp = commands.add_parser("compare", help="compare two figure directories and write the review")
    cmp.add_argument("baseline", type=Path, help="figures of the base branch (may be missing: every figure is new)")
    cmp.add_argument("current", type=Path, help="figures of this run")
    cmp.add_argument("--out", type=Path, required=True, help="directory of the review")
    cmp.add_argument("--level", type=int, default=CHANGED_LEVEL, help="channel difference a changed pixel exceeds (default %(default)s)")
    cmp.add_argument("--share", type=float, default=CHANGED_SHARE, help="share of changed pixels a changed figure exceeds (default %(default)s)")
    check = commands.add_parser("check", help="exit 1 when a review is needed and the pull request does not tick its checklist")
    check.add_argument("review", type=Path, help="review.json of compare")
    check.add_argument("--pr-body", type=Path, required=True, help="the pull request description")
    base = commands.add_parser("baseline", help="print the run id of the newest good example-figures artifact of a branch")
    base.add_argument("--repo", required=True)
    base.add_argument("--branch", required=True)
    notes = commands.add_parser("release-notes", help="print the release notes section that links the reviewed figures")
    notes.add_argument("--repo", required=True)
    notes.add_argument("--sha", required=True, help="the released commit")
    args = parser.parse_args(argv)

    if args.command == "baseline":
        artifact = choose_baseline(list_artifacts(args.repo, FIGURES_ARTIFACT), args.branch, lambda run: gh_jobs(args.repo, run))
        if artifact is None:
            print(f"no {FIGURES_ARTIFACT} artifact of a successful {FIGURES_JOB} job on {args.branch}", file=sys.stderr)
            return 1
        print(artifact["workflow_run"]["id"])
        return 0
    if args.command == "release-notes":
        def is_ancestor(sha: str) -> bool:
            return subprocess.run(["git", "merge-base", "--is-ancestor", sha, args.sha], capture_output=True).returncode == 0

        print(release_notes(list_artifacts(args.repo, REVIEW_ARTIFACT), args.repo, is_ancestor), end="")
        return 0

    if args.command == "check":
        result = json.loads(args.review.read_text(encoding="utf-8"))
        if not result.get("needs_review"):
            print("No gallery figure changed")
            return 0
        body = args.pr_body.read_text(encoding="utf-8") if args.pr_body.is_file() else ""
        if not checklist_ticked(body):
            print(f"::error::The gallery figures changed: look at the {REVIEW_ARTIFACT} artifact and tick the figure review checklist "
                  f"({CHECKLIST}) in the pull request description, then re-run this job")
            return 1
        print("The figure review checklist is ticked in the pull request description")
        return 0

    review = compare(args.baseline, args.current, args.out, args.level, args.share)
    print(_counts(review))
    for figure in review.figures:
        print(f"  {figure.status:8} {figure.figure} ({100 * figure.share:.3f} % of the pixels)")
    for name in review.placement:
        print(f"  placement record differs: {name}")
    return 0

if __name__ == "__main__":
    sys.exit(main())
