#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Generate the acquisition error catalogue page from src/libs/mne/acq/acq_error.{h,cpp}.
"""Generate the acquisition error catalogue page from the C++ source.

Every ``StreamErrorCode`` carries a catalogue entry (``kCatalogue`` in
``src/libs/mne/acq/stream_error.cpp``): name, message, fix and a documentation
anchor such as ``acq-errors#timeout``. The anchor is relative to the user
manual, so it resolves to ``https://mne-cpp.github.io/docs/manual/acq-errors#timeout``.
This script writes that page, ``doc/website/docs/manual/acq-errors.mdx``, with
one heading per code whose id is the anchor, reading the catalogue from the
C++ table and the numeric values and cause descriptions from the
``StreamErrorCode`` enum in ``stream_error.h``. Code and page therefore cannot drift:
``--check`` fails when the committed page differs from the generated one, and
generation fails when an entry is malformed (unknown code, an anchor that
points to another page, duplicate anchors, a code without an entry).

Usage
-----
    python3 scripts/doxy2mdx/generate_acq_errors.py           # rewrite the page
    python3 scripts/doxy2mdx/generate_acq_errors.py --check   # fail when stale

Exit codes
----------
    0   page written, or the committed page is current
    1   the committed page is stale or missing, or the catalogue is malformed
"""

from __future__ import annotations

import argparse
import re
import sys
from dataclasses import dataclass
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
HEADER = Path("src/libs/mne/acq/stream_error.h")
SOURCE = Path("src/libs/mne/acq/stream_error.cpp")
PAGE = Path("doc/website/docs/manual/acq-errors.mdx")
PAGE_SLUG = PAGE.stem
SITE_BASE = "https://mne-cpp.github.io/docs/manual/"
GENERATOR = "scripts/doxy2mdx/generate_acq_errors.py"

ANCHOR_ID = re.compile(r"^[a-z0-9]+(?:-[a-z0-9]+)*$")
ENUM_BLOCK = re.compile(r"enum\s+class\s+StreamErrorCode\b[^{]*\{(.*?)\};", re.S)
ENUM_ENTRY = re.compile(r"^\s*(\w+)\s*=\s*(\d+)\s*,?\s*(?:/\*\*<\s*(.*?)\s*\*/)?", re.M)
TABLE_BLOCK = re.compile(r"kCatalogue\s*\{\{(.*?)\}\};", re.S)


class CatalogueError(Exception):
    """The C++ catalogue cannot be turned into a page."""


@dataclass(frozen=True)
class ErrorEntry:
    """One catalogue entry, joined with its enum value and cause."""

    name: str
    value: int
    cause: str
    message: str
    fix: str
    anchor: str

    @property
    def anchor_id(self) -> str:
        """The heading id on the page, the part of the anchor after ``#``."""
        return self.anchor.split("#", 1)[1]

    @property
    def data_path(self) -> bool:
        """True for the allocation-free data-path codes (values 1-99)."""
        return 0 < self.value < 100


def _strip_comments(text: str) -> str:
    """Remove // and /* */ comments outside string literals."""
    out: list[str] = []
    i = 0
    while i < len(text):
        c = text[i]
        if c == '"':
            j = i + 1
            while text[j] != '"':
                j += 2 if text[j] == "\\" else 1
            out.append(text[i:j + 1])
            i = j + 1
        elif text.startswith("//", i):
            i = text.find("\n", i)
            i = len(text) if i < 0 else i
        elif text.startswith("/*", i):
            i = text.index("*/", i) + 2
        else:
            out.append(c)
            i += 1
    return "".join(out)


def _split_entries(body: str) -> list[str]:
    """Split the table body into the text inside each top-level ``{...}``."""
    entries: list[str] = []
    depth = 0
    start = 0
    i = 0
    while i < len(body):
        c = body[i]
        if c == '"':
            i += 1
            while body[i] != '"':
                i += 2 if body[i] == "\\" else 1
        elif c == "{":
            if depth == 0:
                start = i + 1
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                entries.append(body[start:i])
        i += 1
    if depth != 0:
        raise CatalogueError("unbalanced braces in kCatalogue")
    return entries


def _fields(entry: str) -> list[str]:
    """Split one entry into its fields; adjacent string literals are concatenated."""
    fields: list[str] = []
    current: list[str] = []
    literal: list[str] | None = None
    i = 0
    while i < len(entry):
        c = entry[i]
        if c == '"':
            j = i + 1
            while entry[j] != '"':
                j += 2 if entry[j] == "\\" else 1
            raw = entry[i + 1:j]
            literal = (literal or []) + [bytes(raw, "utf-8").decode("unicode_escape")]
            i = j + 1
            continue
        if c == ",":
            fields.append("".join(literal) if literal is not None else "".join(current).strip())
            current, literal = [], None
        elif not c.isspace() or literal is None:
            current.append(c)
        i += 1
    fields.append("".join(literal) if literal is not None else "".join(current).strip())
    return fields


def parse_enum(header_text: str) -> dict[str, tuple[int, str]]:
    """Return ``{name: (value, cause)}`` of the ``StreamErrorCode`` enum."""
    block = ENUM_BLOCK.search(header_text)
    if not block:
        raise CatalogueError(f"no enum class StreamErrorCode in {HEADER}")
    codes: dict[str, tuple[int, str]] = {}
    for name, value, cause in ENUM_ENTRY.findall(block.group(1)):
        codes[name] = (int(value), " ".join((cause or "").split()))
    if not codes:
        raise CatalogueError(f"StreamErrorCode in {HEADER} has no enumerators")
    return codes


def parse_catalogue(source_text: str, header_text: str) -> list[ErrorEntry]:
    """Parse ``kCatalogue`` of stream_error.cpp and join it with the enum of stream_error.h.

    Raises CatalogueError when an entry is malformed, names an unknown code, repeats a code or an anchor,
    has an anchor that does not point to the page, or when an enumerator has no entry.
    """
    codes = parse_enum(header_text)
    table = TABLE_BLOCK.search(_strip_comments(source_text))
    if not table:
        raise CatalogueError(f"no kCatalogue table in {SOURCE}")
    entries: list[ErrorEntry] = []
    seen_anchors: set[str] = set()
    for raw in _split_entries(table.group(1)):
        fields = _fields(raw)
        if len(fields) != 5 or not fields[0].startswith("C::"):
            raise CatalogueError(f"malformed catalogue entry: {{{' '.join(raw.split())}}}")
        code, name, message, fix, anchor = fields
        code = code[len("C::"):]
        if code not in codes:
            raise CatalogueError(f"catalogue entry {code} is not a StreamErrorCode")
        if name != code:
            raise CatalogueError(f"catalogue entry C::{code} has the name '{name}'")
        page, _, anchor_id = anchor.partition("#")
        if page != PAGE_SLUG or not ANCHOR_ID.match(anchor_id):
            raise CatalogueError(f"{code}: anchor '{anchor}' is not '{PAGE_SLUG}#<lower-case-id>'")
        if anchor in seen_anchors:
            raise CatalogueError(f"{code}: anchor '{anchor}' is used twice")
        if any(e.name == code for e in entries):
            raise CatalogueError(f"{code} has two catalogue entries")
        seen_anchors.add(anchor)
        value, cause = codes[code]
        entries.append(ErrorEntry(code, value, cause, message, fix, anchor))
    missing = sorted(set(codes) - {e.name for e in entries})
    if missing:
        raise CatalogueError("codes without a catalogue entry: " + ", ".join(missing))
    return sorted(entries, key=lambda e: e.value)


def _cell(text: str) -> str:
    """Escape text for a Markdown table cell or an MDX paragraph."""
    return text.replace("|", "\\|").replace("{", "\\{").replace("}", "\\}").replace("<", "&lt;")


def _sentence(text: str) -> str:
    """Return *text* with a final period."""
    text = _cell(text)
    return text if not text or text.endswith((".", "!", "?")) else text + "."


def render(entries: list[ErrorEntry]) -> str:
    """Render the page."""
    out = [
        "---",
        "title: Acquisition Errors",
        "sidebar_label: Acquisition Errors",
        "description: Every error code of the mne_acq acquisition API with its cause and fix",
        "---",
        "",
        f"{{/* Generated by {GENERATOR} from {SOURCE} and {HEADER} — do not edit. */}}",
        "",
        "# Acquisition Errors",
        "",
        "Every error that the acquisition API (`mne_acq`, its FIFF recorder and replay, and the device backends) "
        "can return is a [`StreamError`](../api/acq/stream-error.mdx) with a stable code. Its catalogue entry "
        "([`StreamErrorInfo`](../api/acq/stream-error-info.mdx), returned by `StreamError::info()`) names the cause, the fix "
        "and the anchor of the code on this page; `StreamError::text()` prints the message, the context and the fix, "
        "as [mne_acq](tools-acq.mdx) does on failure. The anchor `acq-errors#<code>` resolves to "
        f"`{SITE_BASE}acq-errors#<code>`.",
        "",
        "Data-path codes (values 1-99) are returned while streaming and never allocate; control-path codes (values "
        "100 and above) come from opening, configuring and controlling devices and streams and may carry a "
        "context string, such as the URI or file path. Code values are part of the ABI and never change.",
        "",
        "| Value | Code | Message |",
        "|---:|---|---|",
    ]
    for e in entries:
        out.append(f"| {e.value} | [`{e.name}`](#{e.anchor_id}) | {_cell(e.message)} |")
    for title, data_path in (("Data Path", True), ("Control Path", False)):
        out += ["", f"## {title}"]
        for e in entries:
            if e.value == 0 or e.data_path != data_path:
                continue
            out += [
                "",
                f"### {e.name} {{#{e.anchor_id}}}",
                "",
                f"`StreamErrorCode::{e.name}` = {e.value}",
                "",
                f"**Message:** {_sentence(e.message)}",
                "",
            ]
            if e.cause and e.cause.rstrip(".") != e.message.rstrip("."):
                out += [f"**Cause:** {_sentence(e.cause)}", ""]
            out.append(f"**Fix:** {_sentence(e.fix)}")
    none = next((e for e in entries if e.value == 0), None)
    if none is not None:
        out += [
            "",
            "## Success",
            "",
            f"### {none.name} {{#{none.anchor_id}}}",
            "",
            f"`StreamErrorCode::{none.name}` = 0 is not an error: `StreamError::ok()` is true and `StreamExpected` holds a "
            "value.",
        ]
    return "\n".join(out) + "\n"


def generate(repo_root: Path = REPO_ROOT) -> str:
    """Return the page generated from the sources under *repo_root*."""
    header = (repo_root / HEADER).read_text(encoding="utf-8")
    source = (repo_root / SOURCE).read_text(encoding="utf-8")
    return render(parse_catalogue(source, header))


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="fail when the committed page differs")
    parser.add_argument("--repo-root", type=Path, default=REPO_ROOT, help=argparse.SUPPRESS)
    args = parser.parse_args(argv)
    try:
        page = generate(args.repo_root)
    except CatalogueError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    target = args.repo_root / PAGE
    if args.check:
        if not target.exists() or target.read_text(encoding="utf-8") != page:
            print(f"error: {PAGE} is stale; run python3 {GENERATOR}", file=sys.stderr)
            return 1
        print(f"OK: {PAGE} is current")
        return 0
    if not target.exists() or target.read_text(encoding="utf-8") != page:
        target.write_text(page, encoding="utf-8")
        print(f"wrote {PAGE}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
