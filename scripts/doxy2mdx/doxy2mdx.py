#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""
doxy2mdx.py — Convert Doxygen XML output to Docusaurus MDX pages for
MNE-CPP's public API reference.

Ported from Skigen's doc/doxygen2mdx.py and adapted to:
  * MNE-CPP's mne:: and mne::disp:: namespaced compound names.
  * Qt-specific Q_SIGNALS: / Q_SLOTS: sections.
  * SPDX-style author headers.
  * Math passthrough for KaTeX (remark-math) in the Docusaurus site.
  * Registry-driven coverage with optional user-guide and Python
    cross-reference admonitions.

CLI
---
    python3 scripts/doxy2mdx/doxy2mdx.py \\
        --xml-dir   doc/xml_out/xml \\
        --out-dir   doc/website/docs/api \\
        --registry  doc/api_registry.json \\
        --generate-sidebars \\
        [--classes mne::Info,...] \\
        [--sidebar-out doc/website/sidebars.api.generated.ts] \\
        [--strict]
"""

from __future__ import annotations

import argparse
import html
import json
import logging
import re
import sys
import textwrap
import xml.etree.ElementTree as ET
from collections import defaultdict
from pathlib import Path
from typing import Dict, Iterable, List, Optional, Tuple

# Importable when this file is loaded by path, as the quality tests do
sys.path.insert(0, str(Path(__file__).resolve().parent))
import generate_examples  # noqa: E402

LOG = logging.getLogger("doxy2mdx")

# ---------------------------------------------------------------------------
# Registry state (loaded once, cached globally)
# ---------------------------------------------------------------------------

_REGISTRY: Optional[dict] = None
_MODULES: Dict[str, dict] = {}
# Files (qualified class names / module names) for which no @author /
# SPDX-style author line could be located.  Every source file in the
# repository is required to carry at least one author, so we abort
# generation if this list is non-empty at the end of the run.
_FILES_WITHOUT_AUTHOR: List[str] = []
_CLASS_INDEX: Dict[str, List[dict]] = {}   # short-name -> list of entries

# Cross-reference map: short class name → relative MDX link path.
# Built by _build_xref_map() after registry load.
_XREF_MAP: Dict[str, str] = {}
# Compiled regex matching any registered class name as a whole word.
# Set by _build_xref_map().
_XREF_RE: Optional[re.Pattern] = None
# Doxygen refid → short class name, populated from XML.
_REFID_MAP: Dict[str, str] = {}

# @snippet support.  Set by main(); listings whose ``filename``
# attribute names a file under src/examples are named regions.
_EXAMPLES_DIR: Optional[Path] = None
_RENDERED_SNIPPETS: List[str] = []   # '<file>#<region>' rendered for the current page
_SNIPPET_ERRORS: List[str] = []
_MARKER_RE = re.compile(r"^\s*//!\s*\[([^\]]+)\]\s*$")
GITHUB_TREE = "https://github.com/mne-tools/mne-cpp/tree/staging"
GITHUB_BLOB = "https://github.com/mne-tools/mne-cpp/blob/staging"

# Namespaces we never document, even if they appear in the XML.
_EXCLUDED_NAMESPACES = {
    "std", "Eigen", "boost", "qt", "Qt",
    "QtPrivate", "ANONYMOUS", "anonymous_namespace",
}


def _load_registry(registry_path: Path) -> None:
    """Load the registry from JSON.  Called once; cached globally."""
    global _REGISTRY, _MODULES, _CLASS_INDEX
    with open(registry_path, encoding="utf-8") as f:
        _REGISTRY = json.load(f)
    _MODULES = _REGISTRY["modules"]
    _CLASS_INDEX.clear()
    for entry in _REGISTRY["classes"]:
        _CLASS_INDEX.setdefault(entry["name"], []).append(entry)


def _build_xref_map(xml_dir: Optional[Path] = None) -> None:
    """Populate ``_XREF_MAP`` and ``_XREF_RE`` from the loaded registry
    **and** the Doxygen XML output directory.

    Phase 1 — registry: every documented class gets its short name
    (``Info``) and its qualified name (``mne::Info``) mapped
    to the Docusaurus page path.

    Phase 2 — Doxygen XML: scan all ``class_*.xml`` / ``struct_*.xml``
    files.  For compounds already in the registry the ``refid`` is cached
    so that ``text_of()`` can resolve ``<ref refid=...>`` tags directly.
    Unregistered compounds get no link (no page exists), but their refid
    is still recorded so the hierarchy / member indices can reference
    them.
    """
    global _XREF_MAP, _XREF_RE, _REFID_MAP
    _XREF_MAP.clear()
    _REFID_MAP.clear()
    for entry in _REGISTRY["classes"]:
        if not entry.get("documented", False):
            continue
        name = entry["name"]
        mod_key = entry.get("module", "core")
        mod = _MODULES.get(mod_key, {})
        dir_slug = mod.get("dir_slug", mod_key)
        slug = page_slug(name, dir_slug)
        link = f"/docs/api/{dir_slug}/{slug}"
        _XREF_MAP[name] = link
        # Also register the qualified name (e.g. "mne::Info")
        qname = entry.get("qualified_name", "")
        if qname and qname != name:
            _XREF_MAP[qname] = link

    # Phase 2: scan Doxygen XML for refid → short-name mapping.
    if xml_dir and xml_dir.exists():
        import os
        for fn in os.listdir(xml_dir):
            if not (fn.startswith(("class_", "struct_")) and fn.endswith(".xml")):
                continue
            try:
                tree = ET.parse(xml_dir / fn)
            except ET.ParseError:
                continue
            cd = tree.find(".//compounddef")
            if cd is None:
                continue
            refid = cd.get("id", "")
            qname = cd.findtext("compoundname", "").strip()
            short = qname.split("::")[-1]
            # Cache refid → short name (for text_of <ref> resolution)
            _REFID_MAP[refid] = short
            # If the short name is already in _XREF_MAP (from registry),
            # also register the qualified variant and refid-based lookup.
            if short in _XREF_MAP:
                if qname and qname != short and qname not in _XREF_MAP:
                    _XREF_MAP[qname] = _XREF_MAP[short]

    if _XREF_MAP:
        # Sort by length descending so longer names match first
        # (e.g. "mne::ChannelInfo" before "ChannelInfo").
        sorted_names = sorted(_XREF_MAP.keys(), key=len, reverse=True)
        escaped = [re.escape(n) for n in sorted_names]
        # Negative lookahead (?!-) prevents matching "MNE" in "MNE-Python"
        _XREF_RE = re.compile(r"\b(" + "|".join(escaped) + r")(?![-])\b")
    else:
        _XREF_RE = None


def linkify_type(type_str: str, *, self_name: str = "") -> str:
    """Replace known MNE-CPP class names in *type_str* with MDX links.

    ``ChannelInfo`` becomes ``[ChannelInfo](/docs/api/fiff/fiff-ch-info)``.
    The class's own name (*self_name*) is never linked to avoid
    self-referential links on a class's own page.

    Existing markdown links ``[...](...)``, inline code spans, and fenced
    code blocks are preserved verbatim so that already-resolved ``<ref>``
    cross-references are not double-linked.
    """
    if not _XREF_RE or not type_str:
        return type_str

    def _replace(m: re.Match) -> str:
        name = m.group(1)
        if name == self_name:
            return name
        return f"[{name}]({_XREF_MAP[name]})"

    # Split the input into protected spans (markdown links, inline code,
    # fenced code blocks) and free text.  Only apply the regex to free text.
    _PROTECTED_RE = re.compile(
        r"```[\s\S]*?```"       # fenced code blocks
        r"|(`+)(?!`)[\s\S]*?(?<!`)\1(?!`)"  # inline code spans, any backtick run length
        r"|\[[^\]]*\]\([^)]*\)" # markdown links
    )
    parts: List[str] = []
    last = 0
    for pm in _PROTECTED_RE.finditer(type_str):
        # Process the gap before this protected span
        gap = type_str[last:pm.start()]
        if gap:
            parts.append(_XREF_RE.sub(_replace, gap))
        parts.append(pm.group(0))  # keep protected span unchanged
        last = pm.end()
    # Process trailing text after the last protected span
    tail = type_str[last:]
    if tail:
        parts.append(_XREF_RE.sub(_replace, tail))
    return "".join(parts)


def module_for(qualified: str) -> Optional[dict]:
    """Resolve a qualified class name (``mne::Info``) to its registry
    entry by the leaf name, which is unique across the registry.
    Returns ``None`` if no match is registered.
    """
    candidates = _CLASS_INDEX.get(qualified.split("::")[-1], [])
    return candidates[0] if candidates else None


# ---------------------------------------------------------------------------
# URL slug helpers
# ---------------------------------------------------------------------------

def class_slug(qualified: str) -> str:
    """``mne::Info`` -> ``fiff-info`` (kebab-case of leaf)."""
    short = qualified.split("::")[-1]
    slug = re.sub(r"(?<=[a-z0-9])(?=[A-Z])", "-", short)
    slug = re.sub(r"(?<=[A-Z])(?=[A-Z][a-z])", "-", slug)
    return slug.lower()


def page_slug(qualified: str, dir_slug: str) -> str:
    """Return the on-disk/URL slug for a class or module page.

    Identical to :func:`class_slug` except that a facade class whose slug
    would equal the library folder name (e.g. ``mne::Fiff`` under the
    ``fiff`` library) is disambiguated with a ``-class`` suffix.  Without
    this, Docusaurus treats the file as the folder's index page and it
    collides with the generated ``index.mdx`` overview, producing a
    duplicate route and dropping the sidebar on that library's pages.
    """
    slug = class_slug(qualified)
    if slug == dir_slug:
        slug = f"{slug}-class"
    return slug


# ---------------------------------------------------------------------------
# SPDX author scraping
# ---------------------------------------------------------------------------

_SPDX_AUTHOR_RE = re.compile(
    r"([A-ZÄÖÜ][\w\-.' ]+?)\s*<([^>]+@[^>]+)>"
)
_SPDX_HEADER_RE = re.compile(r"SPDX-License-Identifier", re.IGNORECASE)


def read_spdx_authors(header_path: Path) -> List[Tuple[str, str]]:
    """Scrape the first 40 lines of *header_path* for SPDX-style author
    entries. Recognises the canonical v3 layout: a single ``@author``
    Doxygen tag introduces a semicolon-separated list whose entries can
    span one or more continuation lines (no ``@`` prefix).  Returns
    ``[(name, email), ...]`` in file order, or ``[]`` when the file is
    missing or carries no SPDX block.
    """
    if not header_path or not header_path.exists():
        return []
    authors: List[Tuple[str, str]] = []
    saw_spdx = False
    in_author = False
    try:
        with open(header_path, encoding="utf-8", errors="replace") as f:
            for i, line in enumerate(f):
                if i >= 40:
                    break
                if _SPDX_HEADER_RE.search(line):
                    saw_spdx = True
                    continue
                # Strip the Doxygen ``*`` / ``//`` / ``#`` line prefix.
                body = re.sub(r"^\s*[*/#]+\s?", "", line).rstrip()
                if body.startswith("@author"):
                    in_author = True
                    rest = body[len("@author"):]
                elif body.startswith("@"):
                    in_author = False
                    continue
                elif in_author:
                    rest = body
                else:
                    continue
                for m in _SPDX_AUTHOR_RE.finditer(rest):
                    authors.append((m.group(1).strip(), m.group(2).strip()))
    except OSError:
        return []
    return authors if saw_spdx else []


# ---------------------------------------------------------------------------
# XML text extraction
# ---------------------------------------------------------------------------

def text_of(el) -> str:
    if el is None:
        return ""
    parts: List[str] = []
    if el.text:
        parts.append(el.text)
    for child in el:
        parts.append(_inline(child, el.tag))
        if child.tail:
            parts.append(child.tail)
    return "".join(parts)


def _inline(child, parent_tag: str) -> str:
    """Markdown for one child element of a Doxygen description (its tail excluded)."""
    tag = child.tag
    parts: List[str] = []
    if tag == "computeroutput":
        code = text_of(child)
        # Doxygen emits an empty element for "@c" before punctuation; a ref inside is already a code link
        if code and not re.fullmatch(r"\[`[^`]*`\]\([^)]*\)", code):
            code = f"`{code}`"
        parts.append(code)
    elif tag == "bold":
        parts.append(f"**{text_of(child)}**")
    elif tag == "emphasis":
        parts.append(f"*{text_of(child)}*")
    elif tag == "ref":
        ref_text = text_of(child)
        refid = child.get("refid", "")
        kindref = child.get("kindref", "")
        # Try refid-based resolution first (most precise).
        resolved = False
        if kindref == "compound" and refid:
            short = _REFID_MAP.get(refid, "")
            if short and short in _XREF_MAP:
                parts.append(f"[`{short}`]({_XREF_MAP[short]})")
                resolved = True
        if not resolved:
            # Fallback: match the text against the xref map.
            ref_short = ref_text.split("::")[-1] if "::" in ref_text else ref_text
            if ref_short in _XREF_MAP:
                parts.append(f"[`{ref_short}`]({_XREF_MAP[ref_short]})")
            elif ref_text in _XREF_MAP:
                parts.append(f"[`{ref_text}`]({_XREF_MAP[ref_text]})")
            else:
                parts.append(f"`{ref_text}`")
    elif tag == "ulink":
        url = child.get("url", "")
        parts.append(f"[{text_of(child)}]({url})")
    elif tag == "formula":
        formula = text_of(child).strip()
        # Doxygen: @f[...]@f] => display math; @f$...@f$ => inline.
        # The XML emission uses \[ \] / $ $ / \( \).
        if formula.startswith("\\[") and formula.endswith("\\]"):
            parts.append(f"\n\n$$\n{formula[2:-2].strip()}\n$$\n\n")
        elif formula.startswith("\\(") and formula.endswith("\\)"):
            parts.append(f"${formula[2:-2].strip()}$")
        elif formula.startswith("$") and formula.endswith("$"):
            parts.append(formula)
        else:
            parts.append(f"${formula}$")
    elif tag == "simplesect":
        kind = child.get("kind", "")
        body = text_of(child).strip()
        if kind == "return":
            parts.append(f"\n\n**Returns:** {body}\n\n")
        elif kind == "note":
            parts.append(f"\n\n:::note\n{body}\n:::\n\n")
        elif kind == "see":
            parts.append(f"\n\n**See also:** {body}\n\n")
        elif kind == "warning":
            parts.append(f"\n\n:::warning\n{body}\n:::\n\n")
        else:
            parts.append(body)
    elif tag == "parameterlist":
        pass  # handled separately
    elif tag == "para":
        parts.append(text_of(child))
        parts.append("\n\n")
    elif tag in ("sect1", "sect2", "sect3"):
        parts.append(text_of(child))
    elif tag == "title":
        depth = {"sect1": "##", "sect2": "###", "sect3": "####"}.get(parent_tag, "##")
        parts.append(f"\n\n{depth} {text_of(child)}\n\n")
    elif tag == "itemizedlist":
        parts.append("\n\n")
        for item in child.findall("listitem"):
            parts.append(f"- {text_of(item).strip()}\n")
        parts.append("\n")
    elif tag == "table":
        parts.append(render_table(child))
    elif tag == "programlisting":
        parts.append(render_code_block(child))
    elif tag == "sp":
        parts.append(" ")
    else:
        parts.append(text_of(child))
    return "".join(parts)


def render_table(table_el) -> str:
    rows = table_el.findall("row")
    if not rows:
        return ""
    lines: List[str] = []
    for i, row in enumerate(rows):
        cells = [text_of(e).strip().replace("\n", " ") for e in row.findall("entry")]
        lines.append("| " + " | ".join(cells) + " |")
        if i == 0:
            lines.append("|" + "|".join(["---"] * len(cells)) + "|")
    return "\n" + "\n".join(lines) + "\n\n"


def _codeline_text(codeline) -> str:
    parts: List[str] = []
    for hl in codeline:
        t = hl.text or ""
        for sub in hl:
            if sub.tag == "sp":
                t += " "
            else:
                t += sub.text or ""
            if sub.tail:
                t += sub.tail
        parts.append(t)
        if hl.tail:
            parts.append(hl.tail)
    return "".join(parts)


def example_regions(source: Path) -> Dict[str, List[str]]:
    """Balanced ``//! [name]`` regions of an example file: name -> lines between the markers."""
    lines = source.read_text(encoding="utf-8").splitlines()
    marks: Dict[str, List[int]] = defaultdict(list)
    for index, line in enumerate(lines):
        match = _MARKER_RE.match(line)
        if match:
            marks[match.group(1)].append(index)
    return {name: lines[at[0] + 1:at[1]] for name, at in marks.items() if len(at) == 2}


def render_snippet(filename: str, code: List[str]) -> str:
    """Render an @snippet listing after checking it is exactly one named region of *filename*.

    The rendered block is the source region with its common indentation
    removed (``textwrap.dedent``); that is the only normalisation.
    """
    source = _EXAMPLES_DIR / filename if _EXAMPLES_DIR else None
    if not code:
        _SNIPPET_ERRORS.append(f"@snippet {filename}: empty listing (missing region or ambiguous file name)")
        return ""
    if source is None or not source.is_file():
        _SNIPPET_ERRORS.append(f"@snippet {filename}: no such file under src/examples")
        return ""
    matches = [name for name, lines in example_regions(source).items() if lines == code]
    if len(matches) != 1:
        _SNIPPET_ERRORS.append(f"@snippet {filename}: listing matches {len(matches)} regions of the source, expected 1")
        return ""
    _RENDERED_SNIPPETS.append(f"{filename}#{matches[0]}")
    body = textwrap.dedent("\n".join(code)).strip("\n")
    return f'\n```cpp title="src/examples/{filename}"\n{body}\n```\n\n'


def render_code_block(listing_el) -> str:
    lines = [_codeline_text(codeline) for codeline in listing_el.findall("codeline")]
    filename = listing_el.get("filename")
    if filename and not filename.startswith("."):
        return render_snippet(filename, lines)
    return f"\n```cpp\n" + "\n".join(lines) + "\n```\n\n"


# ---------------------------------------------------------------------------
# C++ type beautifier
# ---------------------------------------------------------------------------

_EIGEN_MATRIX_RE = re.compile(
    r"Eigen::Matrix\s*<\s*(?P<scalar>[\w:]+)\s*,\s*"
    r"(?P<rows>[\w\-]+)\s*,\s*(?P<cols>[\w\-]+)"
    r"(?:\s*,[^<>]*)?\s*>"
)

_SCALAR_SHORT = {
    "double": "d", "float": "f", "int": "i",
    "std::complex<double>": "cd", "std::complex<float>": "cf",
}

_DIM_TOKEN = {"-1": "X", "Dynamic": "X", "1": "1", "2": "2", "3": "3", "4": "4"}


def _shorten_eigen_matrix(m: re.Match) -> str:
    scalar = m.group("scalar")
    rows = _DIM_TOKEN.get(m.group("rows"), m.group("rows"))
    cols = _DIM_TOKEN.get(m.group("cols"), m.group("cols"))
    short_scalar = _SCALAR_SHORT.get(scalar)
    if short_scalar is None:
        return m.group(0)
    if rows == "X" and cols == "X":
        return f"Eigen::MatrixX{short_scalar}"
    if cols == "1":
        if rows == "X":
            return f"Eigen::VectorX{short_scalar}"
        return f"Eigen::Vector{rows}{short_scalar}"
    if rows == "1":
        if cols == "X":
            return f"Eigen::RowVectorX{short_scalar}"
        return f"Eigen::RowVector{cols}{short_scalar}"
    if rows == cols and rows in {"2", "3", "4"}:
        return f"Eigen::Matrix{rows}{short_scalar}"
    return f"Eigen::Matrix<{scalar}, {rows}, {cols}>"


def beautify_type(t: str) -> str:
    """Collapse noisy template forms into something readable."""
    if not t:
        return ""
    t = t.replace("`", "").strip()
    # Strip class/struct keyword prefixes
    t = re.sub(r"\b(class|struct|typename|enum)\s+", "", t)
    # Strip MNE-CPP *_EXPORT macro suffixes ("IOSHARED_EXPORT Info")
    t = re.sub(r"\b\w+SHARED_EXPORT\s+", "", t)
    t = re.sub(r"\b\w+_EXPORT\b", "", t)
    # Collapse Eigen::Matrix<...> down to short forms (best-effort)
    for _ in range(3):
        new_t = _EIGEN_MATRIX_RE.sub(_shorten_eigen_matrix, t)
        if new_t == t:
            break
        t = new_t
    # Normalise spaces inside QSharedPointer<X>
    t = re.sub(r"QSharedPointer\s*<\s*([^<>]+?)\s*>", r"QSharedPointer<\1>", t)
    t = re.sub(r"QSharedPointer<\s*([^<>]+?)\s*>", r"QSharedPointer<\1>", t)
    # Common Eigen::Ref unwrapping
    t = re.sub(r"const\s+Eigen::Ref<\s*const\s+([^<>]+?)\s*>\s*&", r"\1", t)
    t = re.sub(r"Eigen::Ref<\s*const\s+([^<>]+?)\s*>\s*&", r"\1", t)
    t = re.sub(r"Eigen::Ref<\s*([^<>]+?)\s*>\s*&", r"\1", t)
    # Collapse repeated whitespace
    t = re.sub(r"\s{2,}", " ", t).strip()
    return t


# ---------------------------------------------------------------------------
# Param / return / note extraction
# ---------------------------------------------------------------------------

def extract_params(detail_el) -> List[Tuple[str, str]]:
    out: List[Tuple[str, str]] = []
    if detail_el is None:
        return out
    for plist in detail_el.findall(".//parameterlist[@kind='param']"):
        for item in plist.findall("parameteritem"):
            name_el = item.find(".//parametername")
            desc_el = item.find("parameterdescription")
            name = (text_of(name_el).strip() if name_el is not None else "").strip("`")
            desc = re.sub(r"\s*\n\s*", " ",
                          text_of(desc_el).strip() if desc_el is not None else "")
            out.append((name, desc))
    return out


def extract_return(detail_el) -> str:
    if detail_el is None:
        return ""
    for ss in detail_el.findall(".//simplesect[@kind='return']"):
        return text_of(ss).strip()
    return ""


def extract_notes(detail_el) -> List[str]:
    if detail_el is None:
        return []
    return [text_of(ss).strip()
            for ss in detail_el.findall(".//simplesect[@kind='note']")]


def extract_doxygen_authors(detail_el) -> List[str]:
    """Fallback when no SPDX block exists: pull plain ``@author`` lines."""
    if detail_el is None:
        return []
    out: List[str] = []
    for ss in detail_el.findall(".//simplesect[@kind='author']"):
        a = text_of(ss).strip()
        if a:
            out.append(a)
    return out


def extract_body_text(detail_el) -> str:
    if detail_el is None:
        return ""
    parts: List[str] = []
    for child in detail_el:
        if child.tag != "para":
            continue
        text_parts: List[str] = []
        if child.text:
            text_parts.append(child.text)
        has_content = bool(child.text and child.text.strip())
        for sub in child:
            if sub.tag in ("parameterlist", "simplesect"):
                continue
            has_content = True
            text_parts.append(_inline(sub, child.tag))
            if sub.tail:
                text_parts.append(sub.tail)
        if has_content:
            body = "".join(text_parts).strip()
            if body:
                parts.append(body)
    return "\n\n".join(parts)


# ---------------------------------------------------------------------------
# Section iteration: Qt slots/signals + public methods
# ---------------------------------------------------------------------------

def _public_members(section) -> List:
    return [m for m in section.findall("memberdef[@kind='function']")
            if m.get("prot") == "public"]


# ---------------------------------------------------------------------------
# Mermaid inheritance diagram
# ---------------------------------------------------------------------------

def _mermaid_safe(name: str) -> str:
    """Strip namespace prefixes and make a Mermaid-safe identifier."""
    short = name.split("::")[-1]
    # Mermaid identifiers: alphanumeric + underscore
    return re.sub(r"[^A-Za-z0-9_]", "_", short)


def _mermaid_click(node_id: str, link: str) -> str:
    """Mermaid ``click ... href`` line; the URL is relative to the API page, which Mermaid does not prefix with the baseUrl."""
    relative = "../.." + link.removeprefix("/docs/api") + "/"
    return f'    click {node_id} href "{relative}"'


def _render_inheritance_diagram(compounddef, short_name: str,
                                 lines: List[str]) -> None:
    """Emit a Mermaid ``classDiagram`` block showing base and derived
    classes extracted from the Doxygen XML ``<basecompoundref>`` and
    ``<derivedcompoundref>`` elements.  Skips the section entirely when
    there are no inheritance relationships."""
    bases = compounddef.findall("basecompoundref")
    derived = compounddef.findall("derivedcompoundref")
    if not bases and not derived:
        return

    me = _mermaid_safe(short_name)
    diagram_lines: List[str] = ["classDiagram"]
    seen_edges: set = set()

    for b in bases:
        parent = b.text or ""
        parent_short = parent.split("::")[-1]
        parent_id = _mermaid_safe(parent_short)
        edge = (parent_id, me)
        if edge not in seen_edges:
            diagram_lines.append(f"    {parent_id} <|-- {me}")
            seen_edges.add(edge)
            # Link the parent if it's a registered class
            if parent_short in _XREF_MAP:
                diagram_lines.append(_mermaid_click(parent_id, _XREF_MAP[parent_short]))

    for d in derived:
        child = d.text or ""
        child_short = child.split("::")[-1]
        child_id = _mermaid_safe(child_short)
        edge = (me, child_id)
        if edge not in seen_edges:
            diagram_lines.append(f"    {me} <|-- {child_id}")
            seen_edges.add(edge)
            if child_short in _XREF_MAP:
                diagram_lines.append(_mermaid_click(child_id, _XREF_MAP[child_short]))

    lines.append("### Inheritance")
    lines.append("")
    lines.append("```mermaid")
    lines.extend(diagram_lines)
    lines.append("```")
    lines.append("")


# ---------------------------------------------------------------------------
# Method rendering
# ---------------------------------------------------------------------------

def _render_method(func, lines: List[str], *, self_name: str = "") -> None:
    name = func.findtext("name", "")
    param_names = [p.findtext("declname", "") for p in func.findall("param")]
    param_names = [p for p in param_names if p]
    # Escape brackets so Markdown doesn't parse operator[] as a link
    display_name = name.replace("[", "\\[").replace("]", "\\]")
    heading = f"{display_name}({', '.join(param_names)})"
    lines.append(f"### {heading}")
    lines.append("")

    brief = text_of(func.find("briefdescription")).strip()
    detail_el = func.find("detaileddescription")
    body = extract_body_text(detail_el)
    if brief:
        lines.append(linkify_type(brief, self_name=self_name))
        lines.append("")
    if body:
        lines.append(linkify_type(body, self_name=self_name))
        lines.append("")

    xml_params: Dict[str, str] = {}
    for p in func.findall("param"):
        pname = p.findtext("declname", "")
        ptype = text_of(p.find("type")).strip()
        xml_params[pname] = ptype

    params = extract_params(detail_el)
    if params:
        lines.append("**Parameters:**")
        lines.append("")
        for pname, pdesc in params:
            display_type = beautify_type(xml_params.get(pname, ""))
            if display_type:
                linked = linkify_type(display_type, self_name=self_name)
                lines.append(f"- **{pname}** : *{linked}*")
            else:
                lines.append(f"- **{pname}**")
            if pdesc:
                lines.append(f"  {pdesc}")
            lines.append("")

    ret = extract_return(detail_el)
    if ret:
        display_ret = beautify_type(text_of(func.find("type")).strip())
        lines.append("**Returns:**")
        lines.append("")
        if display_ret:
            linked_ret = linkify_type(display_ret, self_name=self_name)
            lines.append(f"- *{linked_ret}* — {ret}")
        else:
            lines.append(f"- {ret}")
        lines.append("")

    for note in extract_notes(detail_el):
        lines.append(f":::note\n{note}\n:::")
        lines.append("")

    lines.append("---")
    lines.append("")


# ---------------------------------------------------------------------------
# MDX generation per class
# ---------------------------------------------------------------------------

_OWN_JSX = "<Connections topics={"


def _escape_mdx_bare_lt(content: str) -> str:
    """HTML-escape every ``<`` / ``>`` and backslash-escape every
    ``{`` / ``}`` that appears outside fenced code blocks and inline code
    spans.  We never emit raw JSX/HTML tags or MDX expressions from
    Doxygen content, so this prevents MDX from misreading C++ snippets
    such as ``std::pair<X, Y>`` or prose like ``{0 -> lh, 1 -> rh}`` as
    JSX/JS."""
    out: List[str] = []
    i, n = 0, len(content)
    while i < n:
        # The one JSX element this generator writes itself, always on its own line.
        if content.startswith(_OWN_JSX, i) and (i == 0 or content[i - 1] == "\n"):
            end = content.find("\n", i)
            end = n if end == -1 else end
            out.append(content[i:end])
            i = end
            continue
        if content.startswith("```", i):
            end = content.find("```", i + 3)
            end = n if end == -1 else end + 3
            out.append(content[i:end])
            i = end
            continue
        if content[i] == "`":
            end = content.find("`", i + 1)
            end = n if end == -1 else end + 1
            out.append(content[i:end])
            i = end
            continue
        ch = content[i]
        if ch == "<":
            out.append("&lt;")
        elif ch == ">":
            out.append("&gt;")
        elif ch == "{":
            out.append("\\{")
        elif ch == "}":
            out.append("\\}")
        else:
            out.append(ch)
        i += 1
    return "".join(out)


_DATASET_LABELS = {
    "mne-cpp-test-data": "[mne-cpp-test-data](https://github.com/mne-tools/mne-cpp-test-data)",
    "MNE-sample-data": "[MNE sample data](https://mne.tools/stable/documentation/datasets.html#sample)",
}


def _render_example_section(reg_entry: dict,
                            repo_root: Path,
                            lines: List[str]) -> None:
    """Append an ``## Example`` section linking the registry entry's example.

    Code is never copied here: it appears only as verified @snippet regions
    in the class description.
    """
    example = reg_entry.get("example")
    if reg_entry.get("example_exempt"):
        _render_exempt_example_section(reg_entry, repo_root, lines)
    if not example:
        return
    ex_dir = repo_root / "src" / "examples" / example
    lines.append("## Example")
    lines.append("")
    if not (ex_dir / "main.cpp").exists():
        lines.append(f":::warning[Example `{example}` not found]")
        lines.append(f"The registry references `src/examples/{example}/` but no")
        lines.append("`main.cpp` was found at that path.")
        lines.append(":::")
        lines.append("")
        return
    mode = reg_entry.get("example_mode", "compile")
    group = generate_examples.primary_library(ex_dir, repo_root)
    if group:
        brief = generate_examples.example_info(ex_dir)[1]
        lines.append(f"- Start here: [{example}](../../examples/{group}/{example}.mdx) — "
                     f"{generate_examples.mdx_text(brief)}.")
    lines.append(f"- Full source: [`src/examples/{example}/main.cpp`]"
                 f"({GITHUB_TREE}/src/examples/{example}/main.cpp)")
    lines.append(f"- Build target: `{example}`"
                 + (" (runs under CTest)" if mode == "run" else " (compiled in CI)"))
    data = [_DATASET_LABELS.get(item, f"`{item}`") for item in reg_entry.get("required_data", [])]
    if data:
        lines.append(f"- Data: {', '.join(data)}")
    if reg_entry.get("guide"):
        lines.append(f"- Guide: [{reg_entry['guide']}]({reg_entry['guide']})")
    lines.append("")
    for shot in reg_entry.get("screenshots", []):
        lines.append(f"![{shot}](/img/manual/auto/{shot}.png)")
        lines.append("")


def _example_region(repo_root: Path, ref: str) -> List[str]:
    """Dedented lines of the ``//! [region]`` block named by ``<example>/<file>#<region>``."""
    path, _, region = ref.partition("#")
    source = repo_root / "src" / "examples" / path
    if not source.is_file():
        raise SystemExit(f"example_used_in '{ref}': no such file src/examples/{path}")
    marker = f"//! [{region}]"
    found = [i for i, line in enumerate(source.read_text(encoding="utf-8").splitlines()) if line.strip() == marker]
    if len(found) != 2:
        raise SystemExit(f"example_used_in '{ref}': marker {marker} appears {len(found)} times")
    body = source.read_text(encoding="utf-8").splitlines()[found[0] + 1:found[1]]
    return textwrap.dedent("\n".join(body)).splitlines()


def _render_exempt_example_section(reg_entry: dict, repo_root: Path, lines: List[str]) -> None:
    """``## Example`` for a type callers never build: the reason and the examples that exercise it."""
    lines.append("## Example")
    lines.append("")
    lines.append("No example of its own: " + generate_examples.mdx_text(reg_entry["example_exempt_reason"]))
    lines.append("")
    refs = reg_entry.get("example_used_in", [])
    if not refs:
        return
    lines.append("It is exercised by:")
    lines.append("")
    for ref in refs:
        path = ref.partition("#")[0]
        name = path.split("/")[0]
        source = repo_root / "src" / "examples" / name
        libraries = generate_examples.example_info(source)[0]
        lines.append(f"````cpp title=\"src/examples/{path}\"")
        lines.extend(_example_region(repo_root, ref))
        lines.append("````")
        lines.append("")
        target = (f"../../examples/{generate_examples.primary_library(source, repo_root)}/{name}.mdx" if libraries
                  else f"{GITHUB_TREE}/src/examples/{path}")
        lines.append(f"From [{name}]({target}).")
        lines.append("")


EMBEDDED_EXAMPLES = 3


def _render_example_usages(short_name: str, library: str, repo_root: Path, lines: List[str],
                           shown: Iterable[str] = ()) -> None:
    """Append ``## Used in examples``: the first use in the top examples, links to the rest.

    Examples in *shown* are already quoted on the page and are left out.
    """
    found = [use for use in generate_examples.usages(short_name, library, repo_root) if use["name"] not in shown]
    if not found:
        return
    lines.append("## Used in examples")
    lines.append("")
    for use in found[:EMBEDDED_EXAMPLES]:
        link = f"../../examples/{use['group']}/{use['name']}.mdx"
        lines.append(f"### [{use['name']}]({link})")
        lines.append("")
        lines.append(generate_examples.mdx_text(use["brief"]) + ".")
        lines.append("")
        lines.append(f"````cpp title=\"{use['file']}, line {use['line']}\"")
        lines.extend(use["code"])
        lines.append("````")
        lines.append("")
    rest = found[EMBEDDED_EXAMPLES:]
    if rest:
        lines.append("Also used in " + ", ".join(
            f"[{u['name']}](../../examples/{u['group']}/{u['name']}.mdx)" for u in rest) + ".")
        lines.append("")


def _check_registered_snippets(name: str, reg_entry: dict) -> None:
    """Every registry ``example_snippet`` must have been rendered on the page."""
    for ref in reg_entry.get("example_snippet", []):
        if ref not in _RENDERED_SNIPPETS:
            _SNIPPET_ERRORS.append(f"{name}: registry snippet '{ref}' is not rendered from the Doxygen XML")


_PROJECT_RE = re.compile(r"^[ \t]*project\s*\(\s*mne_([A-Za-z0-9_]+)", re.MULTILINE | re.IGNORECASE)


def include_lines(header_rel: str, repo_root: Path) -> List[str]:
    """The include lines of an API page (T11.5): the access header of the library, then the specific header.

    ``header_rel`` is the header relative to ``src/libs/mne`` (``inv/minimum_norm/cmne.h``). The library is the
    nearest directory above it whose ``CMakeLists.txt`` declares ``project(mne_<stem>)``; its access header is
    ``<stem>.h`` there (``<mne/inv/inv.h>``, ``<mne/acq/fiff/acq_fiff.h>``). A header the access header does not
    include (private or opt-in) gets only its own line.
    """
    header_rel = header_rel.replace("\\", "/")
    marker = "src/libs/mne/"
    if marker in header_rel:
        header_rel = header_rel.split(marker, 1)[1]
    specific = f"`#include <mne/{header_rel}>`"
    libs_dir = repo_root / "src" / "libs" / "mne"
    directory = Path(header_rel).parent
    while directory.parts:
        cmake = libs_dir / directory / "CMakeLists.txt"
        match = _PROJECT_RE.search(cmake.read_text(encoding="utf-8")) if cmake.is_file() else None
        if match:
            access = libs_dir / directory / f"{match.group(1)}.h"
            inside = Path(header_rel).relative_to(directory).as_posix()
            if access.name == inside or not access.is_file():
                return [specific]
            if f'#include "{inside}"' not in access.read_text(encoding="utf-8"):
                return [specific]
            return [f"`#include <mne/{directory.as_posix()}/{access.name}>`", "",
                    f"Minimal include: {specific}"]
        directory = directory.parent
    return [specific]


def generate_class_mdx(compounddef,
                       compound_name: str,
                       out_dir: Path,
                       reg_entry: dict,
                       repo_root: Path) -> Path:
    short_name = compound_name.split("::")[-1]
    _RENDERED_SNIPPETS.clear()
    brief = text_of(compounddef.find("briefdescription")).strip()
    detail_el = compounddef.find("detaileddescription")
    body_text = extract_body_text(detail_el) if detail_el is not None else ""
    _check_registered_snippets(compound_name, reg_entry)

    # Resolve source path for SPDX scraping.  Doxygen is configured
    # with ``INPUT = src/libs/mne`` (relative to ``doc/``), so the
    # ``<location file=...>`` values are relative to ``src/libs/mne``,
    # e.g. ``io/fiff/fiff_id.h``.
    loc_el = compounddef.find("location")
    loc_file = loc_el.get("file", "") if loc_el is not None else ""
    src_path: Optional[Path] = None
    if loc_file:
        candidate = Path(loc_file)
        if candidate.is_absolute():
            src_path = candidate
        else:
            src_path = repo_root / "src" / "libs" / "mne" / loc_file
    authors = read_spdx_authors(src_path) if src_path else []
    if not authors:
        for a in extract_doxygen_authors(detail_el):
            authors.append((a, ""))
    if not authors:
        _FILES_WITHOUT_AUTHOR.append(
            f"{compound_name}  ({loc_file or 'unknown location'})"
        )

    # Module info & output folder
    module_key = reg_entry.get("module", "core")
    mod = _MODULES.get(module_key, {})
    dir_slug = mod.get("dir_slug", module_key)
    out_path = out_dir / dir_slug
    out_path.mkdir(parents=True, exist_ok=True)

    slug = page_slug(compound_name, dir_slug)
    out_file = out_path / f"{slug}.mdx"

    sidebar_position = reg_entry.get("sidebar_position")
    guide = reg_entry.get("guide")
    python_equiv = reg_entry.get("python_equiv")
    python_url = reg_entry.get("python_url")
    include_dir = mod.get("include", module_key)

    # ---- assemble ----
    lines: List[str] = []
    lines.append("---")
    lines.append(f"id: {slug}")
    lines.append(f'title: "{compound_name}"')
    lines.append(f"sidebar_label: {short_name}")
    if sidebar_position is not None:
        lines.append(f"sidebar_position: {sidebar_position}")
    lines.append("---")
    lines.append("")
    lines.append(f"# {short_name}")
    lines.append("")

    # Prominent namespace / library banner so every page tells the
    # reader where the symbol lives without scrolling.  The header path
    # is shown by the ``#include`` line a few rows below, so we don't
    # duplicate it here.
    ns = mod.get("namespace") or compound_name.split("::", 1)[0]
    mod_label = mod.get("sidebar_label", module_key)
    banner = f"**Namespace:** `{ns}` &nbsp;·&nbsp; **Library:** {mod_label}"
    if loc_file and not Path(loc_file).is_absolute():
        banner += f" &nbsp;·&nbsp; **Source:** [`{loc_file}`]({GITHUB_BLOB}/src/libs/mne/{loc_file})"
    lines.append(banner)
    lines.append("")

    if guide:
        lines.append(":::tip[See also]")
        lines.append(f"User guide: [{short_name} guide]({guide})")
        lines.append(":::")
        lines.append("")
    if python_equiv:
        if python_url:
            lines.append(":::info[Python equivalent]")
            lines.append(f"[`{python_equiv}`]({python_url}) in MNE-Python.")
            lines.append(":::")
        else:
            lines.append(":::info[Python equivalent]")
            lines.append(f"`{python_equiv}` in MNE-Python.")
            lines.append(":::")
        lines.append("")

    if loc_file:
        lines += include_lines(loc_file, repo_root)
    else:
        lines.append(f"`#include <mne/{include_dir}>`")
    lines.append("")

    topics = [t["id"] for t in _REGISTRY.get("topics", {}).get("entries", []) if short_name in t["classes"]]
    if topics:
        lines.append(f"<Connections topics={{{json.dumps(topics)}}} context=\"api\" current=\"{short_name}\" />")
        lines.append("")

    # Class signature (with template parameters)
    tparams: List[Tuple[str, str]] = []
    for tp in compounddef.findall("templateparamlist/param"):
        tp_type = text_of(tp.find("type")).strip()
        tp_defval = text_of(tp.find("defval")).strip()
        tparams.append((tp_type, tp_defval))

    lines.append("```cpp")
    if tparams:
        tps = [f"{a} = {b}" if b else a for a, b in tparams]
        lines.append(f"template <{', '.join(tps)}>")
    lines.append(f"{compounddef.get('kind', 'class')} {compound_name}")
    lines.append("```")
    lines.append("")

    if brief:
        lines.append(linkify_type(brief, self_name=short_name))
        lines.append("")
    if body_text:
        lines.append(linkify_type(body_text, self_name=short_name))
        lines.append("")

    # --- Inheritance diagram (Mermaid) ---
    _render_inheritance_diagram(compounddef, short_name, lines)

    lines.append("---")
    lines.append("")

    # --- Q_SIGNALS first (Qt convention: read top-down) ---
    signal_sections = compounddef.findall("sectiondef[@kind='signal']")
    signals = [m for sec in signal_sections for m in _public_members(sec)]
    if signals:
        lines.append("## Signals")
        lines.append("")
        for f in signals:
            _render_method(f, lines, self_name=short_name)

    # --- Public slots ---
    pub_slots = []
    for sec in compounddef.findall("sectiondef[@kind='public-slot']"):
        pub_slots.extend(_public_members(sec))
    if pub_slots:
        lines.append("## Public Slots")
        lines.append("")
        for f in pub_slots:
            _render_method(f, lines, self_name=short_name)

    # --- Generic public methods ---
    public_funcs: List = []
    for sec in compounddef.findall("sectiondef[@kind='public-func']"):
        public_funcs.extend(_public_members(sec))
    if public_funcs:
        lines.append("## Public Methods")
        lines.append("")
        for f in public_funcs:
            _render_method(f, lines, self_name=short_name)

    # --- Static methods ---
    static_funcs: List = []
    for sec in compounddef.findall("sectiondef[@kind='public-static-func']"):
        static_funcs.extend(_public_members(sec))
    if static_funcs:
        lines.append("## Static Methods")
        lines.append("")
        for f in static_funcs:
            _render_method(f, lines, self_name=short_name)

    # --- Example (sourced from src/examples/<ex_id>/main.cpp) ---
    _render_example_section(reg_entry, repo_root, lines)
    _render_example_usages(short_name, include_dir, repo_root, lines,
                           {ref.split("/")[0] for ref in reg_entry.get("example_used_in", [])})

    # --- Authors footer (every source file must list its authors;
    #     the generator aborts at the end if any were missed). ---
    lines.append("## Authors of this file")
    lines.append("")
    if authors:
        for name, email in authors:
            if email:
                lines.append(f"- {name} &lt;{email}&gt;")
            else:
                lines.append(f"- {name}")
    lines.append("")

    content = "\n".join(lines)
    content = re.sub(r"\n{4,}", "\n\n\n", content)
    content = _escape_mdx_bare_lt(content)
    out_file.write_text(content, encoding="utf-8")
    LOG.info("generated %s", out_file)
    return out_file


# ---------------------------------------------------------------------------
# Module (header-as-namespace) MDX generation
# ---------------------------------------------------------------------------

def _render_free_function(func, lines: List[str]) -> None:
    """Same as _render_method but uses a fully-qualified call signature."""
    name = func.findtext("name", "")
    param_names = [p.findtext("declname", "") for p in func.findall("param")]
    param_names = [p for p in param_names if p]
    # Escape brackets so Markdown doesn't parse operator[] as a link
    display_name = name.replace("[", "\\[").replace("]", "\\]")
    heading = f"{display_name}({', '.join(param_names)})"
    lines.append(f"### {heading}")
    lines.append("")

    ret_type = beautify_type(text_of(func.find("type")).strip())
    if ret_type:
        param_types = [beautify_type(text_of(p.find("type")).strip())
                       for p in func.findall("param")]
        zipped = ", ".join(
            f"{pt} {pn}".strip() for pt, pn in zip(param_types, param_names)
        )
        lines.append("```cpp")
        lines.append(f"{ret_type} {name}({zipped});")
        lines.append("```")
        lines.append("")

    brief = text_of(func.find("briefdescription")).strip()
    detail_el = func.find("detaileddescription")
    body = extract_body_text(detail_el)
    if brief:
        lines.append(linkify_type(brief))
        lines.append("")
    if body:
        lines.append(linkify_type(body))
        lines.append("")

    xml_params: Dict[str, str] = {}
    for p in func.findall("param"):
        pname = p.findtext("declname", "")
        ptype = text_of(p.find("type")).strip()
        xml_params[pname] = ptype

    params = extract_params(detail_el)
    if params:
        lines.append("**Parameters:**")
        lines.append("")
        for pname, pdesc in params:
            display_type = beautify_type(xml_params.get(pname, ""))
            if display_type:
                linked = linkify_type(display_type)
                lines.append(f"- **{pname}** : *{linked}*")
            else:
                lines.append(f"- **{pname}**")
            if pdesc:
                lines.append(f"  {pdesc}")
            lines.append("")

    ret = extract_return(detail_el)
    if ret:
        lines.append("**Returns:**")
        lines.append("")
        if ret_type:
            linked_ret = linkify_type(ret_type)
            lines.append(f"- *{linked_ret}* — {ret}")
        else:
            lines.append(f"- {ret}")
        lines.append("")

    for note in extract_notes(detail_el):
        lines.append(f":::note\n{note}\n:::")
        lines.append("")

    lines.append("---")
    lines.append("")


def _collect_module_functions(xml_dir: Path,
                              file_compounddef,
                              header_rel: str) -> List:
    """Walk every innernamespace referenced by *file_compounddef* and
    return the public free functions whose ``<location file>`` matches
    *header_rel* (e.g. ``dsp/sphara.h``)."""
    out: List = []
    seen_ids = set()
    for ns_ref in file_compounddef.findall("innernamespace"):
        refid = ns_ref.get("refid")
        if not refid:
            continue
        ns_xml = xml_dir / f"{refid}.xml"
        if not ns_xml.exists():
            continue
        ns_tree = ET.parse(ns_xml)
        ns_def = ns_tree.find(".//compounddef")
        if ns_def is None:
            continue
        ns_name = ns_def.findtext("compoundname", "")
        if ns_name.split("::")[0] in _EXCLUDED_NAMESPACES:
            continue
        for sec in ns_def.findall("sectiondef"):
            for m in sec.findall("memberdef[@kind='function']"):
                if m.get("prot") != "public":
                    continue
                loc = m.find("location")
                if loc is None:
                    continue
                if loc.get("file", "") != header_rel:
                    continue
                mid = m.get("id")
                if mid in seen_ids:
                    continue
                seen_ids.add(mid)
                out.append(m)
    return out


def generate_module_mdx(xml_dir: Path,
                        file_compounddef,
                        reg_entry: dict,
                        out_dir: Path,
                        repo_root: Path) -> Path:
    """Render a header-level MDX page for a free-function module."""
    short_name = reg_entry["name"]
    header_rel = reg_entry["header"]
    _RENDERED_SNIPPETS.clear()
    brief = text_of(file_compounddef.find("briefdescription")).strip()
    detail_el = file_compounddef.find("detaileddescription")
    body_text = extract_body_text(detail_el) if detail_el is not None else ""
    _check_registered_snippets(short_name, reg_entry)

    src_path = repo_root / "src" / "libs" / "mne" / header_rel
    authors = read_spdx_authors(src_path)
    if not authors:
        for a in extract_doxygen_authors(detail_el):
            authors.append((a, ""))
    if not authors:
        _FILES_WITHOUT_AUTHOR.append(f"{short_name}  ({header_rel})")

    module_key = reg_entry.get("module", "core")
    mod = _MODULES.get(module_key, {})
    dir_slug = mod.get("dir_slug", module_key)
    out_path = out_dir / dir_slug
    out_path.mkdir(parents=True, exist_ok=True)
    slug = page_slug(short_name, dir_slug)
    out_file = out_path / f"{slug}.mdx"

    sidebar_position = reg_entry.get("sidebar_position")
    guide = reg_entry.get("guide")
    python_equiv = reg_entry.get("python_equiv")
    python_url = reg_entry.get("python_url")

    funcs = _collect_module_functions(xml_dir, file_compounddef, header_rel)

    lines: List[str] = []
    lines.append("---")
    lines.append(f"id: {slug}")
    lines.append(f'title: "{short_name}"')
    lines.append(f"sidebar_label: {short_name}")
    if sidebar_position is not None:
        lines.append(f"sidebar_position: {sidebar_position}")
    lines.append("---")
    lines.append("")
    lines.append(f"# {short_name}")
    lines.append("")
    ns = mod.get("namespace") or "mne"
    mod_label = mod.get("sidebar_label", module_key)
    lines.append(
        f"**Namespace:** `{ns}` &nbsp;·&nbsp; **Library:** {mod_label}"
    )
    lines.append("")
    lines.append(":::info[Module]")
    lines.append("This page documents a **header-level module** — a collection of free")
    lines.append("functions that share an algorithmic topic. There is no enclosing C++")
    lines.append("class; the functions live directly in the library namespace.")
    lines.append(":::")
    lines.append("")
    if guide:
        lines.append(":::tip[See also]")
        lines.append(f"User guide: [{short_name} guide]({guide})")
        lines.append(":::")
        lines.append("")
    if python_equiv:
        lines.append(":::info[Python equivalent]")
        if python_url:
            lines.append(f"[`{python_equiv}`]({python_url}) in MNE-Python.")
        else:
            lines.append(f"`{python_equiv}` in MNE-Python.")
        lines.append(":::")
        lines.append("")

    lines += include_lines(header_rel, repo_root)
    lines.append("")

    if brief:
        lines.append(linkify_type(brief))
        lines.append("")
    if body_text:
        lines.append(linkify_type(body_text))
        lines.append("")
    lines.append("---")
    lines.append("")

    if funcs:
        lines.append("## Functions")
        lines.append("")
        for f in funcs:
            _render_free_function(f, lines)
    else:
        lines.append(":::warning[No public functions found]")
        lines.append("Doxygen did not report any public free functions for this")
        lines.append("header. Verify the header is parsed and the functions have")
        lines.append("`/** ... */` blocks.")
        lines.append(":::")
        lines.append("")

    # --- Example (sourced from src/examples/<ex_id>/main.cpp) ---
    _render_example_section(reg_entry, repo_root, lines)

    # --- Authors footer (every source file must list its authors). ---
    lines.append("## Authors of this file")
    lines.append("")
    if authors:
        for name, email in authors:
            if email:
                lines.append(f"- {name} &lt;{email}&gt;")
            else:
                lines.append(f"- {name}")
    lines.append("")

    content = "\n".join(lines)
    content = re.sub(r"\n{4,}", "\n\n\n", content)
    content = _escape_mdx_bare_lt(content)
    out_file.write_text(content, encoding="utf-8")
    LOG.info("generated %s", out_file)
    return out_file


# ---------------------------------------------------------------------------
# Sidebar fragment
# ---------------------------------------------------------------------------

def _short_module_label(mod: dict, fallback: str) -> str:
    """Return the human-readable sidebar label for a module. The label
    is taken verbatim from the registry (e.g. ``"FIFF Library"``); the
    namespace (``mne``) is exposed separately in the page header so
    the sidebar can read like ``FIFF Library > FIFFStream``."""
    return mod.get("sidebar_label", fallback)


# Mapping from module key -> source file under doc/api_overviews/ that
# documents that library at a conceptual level (architecture diagram,
# class inventory, MNE-Python / MNE-C cross-reference table).  When present,
# the contents of that file are embedded as the library's API landing page
# (``docs/api/<module>/index.mdx``) and the sidebar category links to it.
_LIBRARY_OVERVIEW_DEV_FILES: Dict[str, str] = {
    "core": "core.mdx",
    "io": "io.mdx",
    "fwd": "fwd.mdx",
    "inv": "inverse.mdx",
    "dsp": "dsp.mdx",
    "connectivity": "connectivity.mdx",
    "channels": "channels.mdx",
    "ml": "ml.mdx",
    "ml_onnx": "ml_onnx.mdx",
    "stats": "stats.mdx",
    "mna": "mna.mdx",
    "engine": "engine.mdx",
    "viz": "viz.mdx",
    "viz_qt": "viz_qt.mdx",
}


def generate_library_overview(module_key: str,
                              mod: dict,
                              out_dir: Path,
                              repo_root: Path) -> Optional[Path]:
    """Write ``docs/api/<module>/index.mdx`` for *module_key* by
    embedding the matching ``doc/api_overviews/<lib>.mdx`` source when
    available.  Returns the written path, or ``None`` when no overview
    source exists for this library."""
    dev_name = _LIBRARY_OVERVIEW_DEV_FILES.get(module_key)
    label = mod.get("sidebar_label", module_key)
    namespace = mod.get("namespace") or "mne"
    dir_slug = mod.get("dir_slug", module_key)
    out_path = out_dir / dir_slug
    out_path.mkdir(parents=True, exist_ok=True)
    out_file = out_path / "index.mdx"

    front = [
        "---",
        "id: index",
        f'title: "{label}"',
        f"sidebar_label: Overview",
        "sidebar_position: 0",
        "---",
        "",
        f"# {label}",
        "",
        f"**Namespace:** `{namespace}` &nbsp;·&nbsp; **Source:** "
        f"`src/libs/mne/{mod.get('include', module_key)}`",
        "",
    ]

    body: str = ""
    if dev_name:
        dev_path = repo_root / "doc" / "api_overviews" / dev_name
        if dev_path.exists():
            raw = dev_path.read_text(encoding="utf-8")
            # Strip any leading frontmatter and the leading H1 (we
            # render our own title above).
            if raw.startswith("---\n"):
                end = raw.find("\n---", 4)
                if end != -1:
                    raw = raw[end + 4:].lstrip("\n")
            raw = re.sub(r"^#\s+[^\n]+\n+", "", raw, count=1)
            body = raw.rstrip() + "\n"
        else:
            LOG.warning("library overview source missing: %s", dev_path)

    if not body:
        body = (
            f"_This library landing page is generated automatically._\n\n"
            f"Use the sidebar to browse every public class in **{label}** "
            f"(`{namespace}`).  A high-level architectural description for "
            f"this library has not been written yet; contributions are "
            f"welcome under "
            f"[`doc/website/docs/development/`]"
            f"(https://github.com/mne-tools/mne-cpp/tree/staging/doc/website/docs/development).\n"
        )

    out_file.write_text("\n".join(front) + body, encoding="utf-8")
    LOG.info("generated library overview %s", out_file)
    return out_file


# ---------------------------------------------------------------------------
# Global index pages: namespaces, classes, files
# ---------------------------------------------------------------------------

def _module_link(out_dir: Path, namespace: str, label: str) -> str:
    """Markdown link to the module overview of *namespace*, or plain code when no overview was generated."""
    # Overviews are written with the sidebar, only for modules with documented classes.
    documented = {entry["module"] for entry in _REGISTRY["classes"] if entry.get("documented", False)}
    for mk, mv in _MODULES.items():
        if mv.get("namespace") == namespace and mk in documented:
            return f"[{label}](/docs/api/{mv.get('dir_slug', mk)}/)"
    return f"`{namespace}`"


def generate_namespace_list(xml_dir: Path, out_dir: Path) -> Path:
    """Generate ``docs/api/namespaces.mdx`` listing every namespace with
    its classes and a brief description."""
    index_tree = ET.parse(xml_dir / "index.xml")
    namespaces: List[Tuple[str, str, List[str]]] = []

    for compound in index_tree.getroot().findall("compound"):
        if compound.get("kind") != "namespace":
            continue
        ns_name = compound.findtext("name", "").strip()
        if not ns_name or ns_name in _EXCLUDED_NAMESPACES:
            continue
        if "::" in ns_name:
            continue  # skip nested namespaces (sub-enums etc.)

        # Get brief from namespace XML
        refid = compound.get("refid", "")
        brief = ""
        members: List[str] = []
        ns_xml = xml_dir / f"{refid}.xml"
        if ns_xml.exists():
            ns_tree = ET.parse(ns_xml)
            ns_def = ns_tree.find(".//compounddef")
            if ns_def is not None:
                brief = text_of(ns_def.find("briefdescription")).strip()
                for ic in ns_def.findall("innerclass"):
                    cname = (ic.text or "").split("::")[-1]
                    if cname:
                        members.append(cname)

        # Map namespace to module
        mod_entry = None
        for mk, mv in _MODULES.items():
            if mv.get("namespace") == ns_name:
                mod_entry = mv
                break

        namespaces.append((ns_name, brief, sorted(members)))

    namespaces.sort(key=lambda x: x[0])

    lines: List[str] = [
        "---",
        "id: namespaces",
        'title: "Namespace List"',
        "sidebar_label: Namespaces",
        "sidebar_position: 1",
        "---",
        "",
        "# Namespace List",
        "",
        "All public namespaces in the MNE-CPP library tree.",
        "",
        "| Namespace | Classes | Description |",
        "|-----------|---------|-------------|",
    ]
    for ns_name, brief, members in namespaces:
        count = len(members)
        mod_link = _module_link(out_dir, ns_name, f"`{ns_name}`")
        lines.append(f"| {mod_link} | {count} | {brief} |")

    lines.append("")

    # Per-namespace class inventory with links
    lines.append("## Class inventory by namespace")
    lines.append("")
    for ns_name, brief, members in namespaces:
        if not members:
            continue
        lines.append(f"### {ns_name}")
        lines.append("")
        for m in members:
            if m in _XREF_MAP:
                lines.append(f"- [{m}]({_XREF_MAP[m]})")
            else:
                lines.append(f"- `{m}`")
        lines.append("")

    out_file = out_dir / "namespaces.mdx"
    out_file.write_text("\n".join(lines), encoding="utf-8")
    LOG.info("generated namespace list %s", out_file)
    return out_file


def generate_class_list(out_dir: Path) -> Path:
    """Generate ``docs/api/classes.mdx`` — an alphabetical list of all
    documented classes with links to their pages."""
    documented = [
        e for e in _REGISTRY["classes"]
        if e.get("documented", False)
    ]
    documented.sort(key=lambda e: e["name"].lower())

    lines: List[str] = [
        "---",
        "id: classes",
        'title: "Class List"',
        "sidebar_label: Classes",
        "sidebar_position: 2",
        "---",
        "",
        "# Class List",
        "",
        f"All {len(documented)} documented public classes in MNE-CPP, "
        "sorted alphabetically.",
        "",
        "| Class | Library | Header |",
        "|-------|---------|--------|",
    ]
    for e in documented:
        name = e["name"]
        mod_key = e.get("module", "core")
        mod = _MODULES.get(mod_key, {})
        label = mod.get("sidebar_label", mod_key)
        header = e.get("header", "")
        link = _XREF_MAP.get(name, "")
        if link:
            lines.append(f"| [{name}]({link}) | {label} | `{header}` |")
        else:
            lines.append(f"| `{name}` | {label} | `{header}` |")

    lines.append("")
    out_file = out_dir / "classes.mdx"
    out_file.write_text("\n".join(lines), encoding="utf-8")
    LOG.info("generated class list %s", out_file)
    return out_file


def generate_file_list(xml_dir: Path, out_dir: Path) -> Path:
    """Generate ``docs/api/files.mdx`` — a list of all documented source
    files grouped by library directory."""
    index_tree = ET.parse(xml_dir / "index.xml")
    files: List[Tuple[str, str]] = []

    for compound in index_tree.getroot().findall("compound"):
        if compound.get("kind") != "file":
            continue
        fname = compound.findtext("name", "").strip()
        if not fname:
            continue
        # Get the file's location
        refid = compound.get("refid", "")
        loc = ""
        fxml = xml_dir / f"{refid}.xml"
        if fxml.exists():
            ftree = ET.parse(fxml)
            fdef = ftree.find(".//compounddef")
            if fdef is not None:
                loc_el = fdef.find("location")
                if loc_el is not None:
                    loc = loc_el.get("file", "")
        files.append((fname, loc))

    # Group by top-level directory (library)
    grouped: Dict[str, List[Tuple[str, str]]] = defaultdict(list)
    for fname, loc in sorted(files, key=lambda x: x[1] or x[0]):
        # loc is relative to src/libs/mne/, e.g. "core/info.h"
        parts = (loc or fname).split("/")
        lib_dir = parts[0] if len(parts) > 1 else "other"
        grouped[lib_dir].append((fname, loc))

    lines: List[str] = [
        "---",
        "id: files",
        'title: "File List"',
        "sidebar_label: Files",
        "sidebar_position: 3",
        "---",
        "",
        "# File List",
        "",
        f"All {len(files)} documented header and source files in the "
        "MNE-CPP library tree, grouped by library directory.",
        "",
    ]
    for lib_dir in sorted(grouped.keys()):
        entries = grouped[lib_dir]
        # Find the module label
        mod_label = lib_dir
        for mk, mv in _MODULES.items():
            if mv.get("include", mk) == lib_dir or mv.get("dir_slug", mk) == lib_dir:
                mod_label = mv.get("sidebar_label", mk)
                break
        lines.append(f"### {mod_label} (`{lib_dir}/`)")
        lines.append("")
        lines.append("| File | Path |")
        lines.append("|------|------|")
        for fname, loc in entries:
            gh_link = (f"[`{fname}`](https://github.com/mne-tools/mne-cpp/blob/"
                       f"staging/src/libs/mne/{loc})")
            lines.append(f"| {gh_link} | `{loc}` |")
        lines.append("")

    out_file = out_dir / "files.mdx"
    out_file.write_text("\n".join(lines), encoding="utf-8")
    LOG.info("generated file list %s", out_file)
    return out_file


def generate_class_hierarchy(xml_dir: Path, out_dir: Path) -> Path:
    """Generate ``docs/api/hierarchy.mdx`` — a global inheritance tree
    rendered as nested Markdown lists, mirroring the Doxygen Class
    Hierarchy page."""
    import os

    # Build parent → [children] adjacency and collect root classes
    # (those with no base class within the documented set).
    children_of: Dict[str, List[str]] = defaultdict(list)
    all_classes: Dict[str, str] = {}  # short_name → qualified_name
    has_parent: set = set()

    for fn in sorted(os.listdir(xml_dir)):
        if not (fn.startswith(("class_", "struct_")) and fn.endswith(".xml")):
            continue
        try:
            tree = ET.parse(xml_dir / fn)
        except ET.ParseError:
            continue
        cd = tree.find(".//compounddef")
        if cd is None:
            continue
        qname = cd.findtext("compoundname", "").strip()
        short = qname.split("::")[-1]
        if not short or short in _EXCLUDED_NAMESPACES:
            continue
        ns = qname.split("::")[0] if "::" in qname else ""
        if ns in _EXCLUDED_NAMESPACES:
            continue
        all_classes[short] = qname

        for base in cd.findall("basecompoundref"):
            parent_name = (base.text or "").strip()
            parent_short = parent_name.split("::")[-1]
            if parent_short and parent_short not in _EXCLUDED_NAMESPACES:
                children_of[parent_short].append(short)
                has_parent.add(short)

    roots = sorted(set(all_classes.keys()) - has_parent)

    def _render_tree(name: str, depth: int, visited: set) -> List[str]:
        if name in visited:
            return []
        visited.add(name)
        indent = "  " * depth
        if name in _XREF_MAP:
            entry = f"{indent}- [{name}]({_XREF_MAP[name]})"
        else:
            entry = f"{indent}- {name}"
        result = [entry]
        for child in sorted(children_of.get(name, [])):
            result.extend(_render_tree(child, depth + 1, visited))
        return result

    tree_lines: List[str] = []
    visited: set = set()
    for root in roots:
        tree_lines.extend(_render_tree(root, 0, visited))

    lines: List[str] = [
        "---",
        "id: hierarchy",
        'title: "Class Hierarchy"',
        "sidebar_label: Class Hierarchy",
        "sidebar_position: 4",
        "---",
        "",
        "# Class Hierarchy",
        "",
        "Inheritance hierarchy of all documented classes. "
        "Classes with links have dedicated API pages.",
        "",
    ]
    lines.extend(tree_lines)
    lines.append("")

    out_file = out_dir / "hierarchy.mdx"
    out_file.write_text("\n".join(lines), encoding="utf-8")
    LOG.info("generated class hierarchy %s", out_file)
    return out_file


def generate_class_members_index(xml_dir: Path, out_dir: Path) -> Path:
    """Generate ``docs/api/class_members.mdx`` — an alphabetical index of
    all public class members (functions, variables, typedefs, enums) across
    every documented class, mirroring the Doxygen 'Class Members' page."""
    import os

    # member_name → [(class_short, member_kind, brief)]
    members: Dict[str, List[Tuple[str, str, str]]] = defaultdict(list)

    for fn in sorted(os.listdir(xml_dir)):
        if not (fn.startswith(("class_", "struct_")) and fn.endswith(".xml")):
            continue
        try:
            tree = ET.parse(xml_dir / fn)
        except ET.ParseError:
            continue
        cd = tree.find(".//compounddef")
        if cd is None:
            continue
        qname = cd.findtext("compoundname", "").strip()
        short = qname.split("::")[-1]
        ns = qname.split("::")[0] if "::" in qname else ""
        if ns in _EXCLUDED_NAMESPACES or short in _EXCLUDED_NAMESPACES:
            continue

        for sec in cd.findall("sectiondef"):
            sec_kind = sec.get("kind", "")
            # Only public sections
            if "public" not in sec_kind and sec_kind not in ("signal",):
                continue
            for m in sec.findall("memberdef"):
                if m.get("prot") != "public":
                    continue
                mname = m.findtext("name", "").strip()
                mkind = m.get("kind", "")
                if not mname or mname.startswith("~"):
                    continue
                brief = text_of(m.find("briefdescription")).strip()
                brief = brief.replace("|", "\\|")  # escape for table
                members[mname].append((short, mkind, brief))

    # Sort members alphabetically
    sorted_members = sorted(members.items(), key=lambda x: x[0].lower())

    # Group by first letter
    letter_groups: Dict[str, List[Tuple[str, List[Tuple[str, str, str]]]]] = defaultdict(list)
    for mname, locations in sorted_members:
        letter = mname[0].upper() if mname[0].isalpha() else "#"
        letter_groups[letter].append((mname, locations))

    total = sum(len(locs) for locs in members.values())
    lines: List[str] = [
        "---",
        "id: class-members",
        'title: "Class Members"',
        "sidebar_label: Class Members",
        "sidebar_position: 5",
        "---",
        "",
        "# Class Members",
        "",
        f"Index of {total} public class members (functions, variables, "
        "typedefs, enums) across all documented classes.",
        "",
        "**Jump to:** "
        + " · ".join(f"[{L}](#{L.lower()})" if L != "#" else f"[\\#](#section-hash)"
                     for L in sorted(letter_groups.keys()))
        + "",
        "",
    ]

    for letter in sorted(letter_groups.keys()):
        anchor = "section-hash" if letter == "#" else letter.lower()
        lines.append(f"## {letter} {{#{anchor}}}")
        lines.append("")
        for mname, locations in letter_groups[letter]:
            for cls_short, mkind, brief in sorted(locations, key=lambda x: x[0].lower()):
                kind_badge = {"function": "fn", "variable": "var",
                              "typedef": "type", "enum": "enum",
                              "signal": "signal", "slot": "slot"}.get(mkind, mkind)
                if cls_short in _XREF_MAP:
                    cls_link = f"[{cls_short}]({_XREF_MAP[cls_short]})"
                else:
                    cls_link = f"`{cls_short}`"
                # Escape bare <>{} so MDX doesn't parse them as JSX
                safe_name = mname.replace("<", "&lt;").replace(">", "&gt;").replace("{", "\\{").replace("}", "\\}")
                safe_brief = brief.replace("<", "&lt;").replace(">", "&gt;").replace("{", "\\{").replace("}", "\\}")
                brief_str = f" — {safe_brief}" if safe_brief else ""
                lines.append(
                    f"- **{safe_name}** `[{kind_badge}]` in {cls_link}{brief_str}"
                )
        lines.append("")

    out_file = out_dir / "class-members.mdx"
    out_file.write_text("\n".join(lines), encoding="utf-8")
    LOG.info("generated class members index %s", out_file)
    return out_file


def generate_namespace_members_index(xml_dir: Path, out_dir: Path) -> Path:
    """Generate ``docs/api/namespace-members.mdx`` — an index of all
    namespace-level symbols (functions, typedefs, enums, variables),
    mirroring the Doxygen 'Namespace Members' page."""
    index_tree = ET.parse(xml_dir / "index.xml")

    # member_name → [(namespace, kind, brief)]
    members: Dict[str, List[Tuple[str, str, str]]] = defaultdict(list)

    for compound in index_tree.getroot().findall("compound"):
        if compound.get("kind") != "namespace":
            continue
        ns_name = compound.findtext("name", "").strip()
        if not ns_name or ns_name in _EXCLUDED_NAMESPACES:
            continue
        if "::" in ns_name:
            continue  # skip nested namespaces

        refid = compound.get("refid", "")
        ns_xml = xml_dir / f"{refid}.xml"
        if not ns_xml.exists():
            continue
        ns_tree = ET.parse(ns_xml)
        ns_def = ns_tree.find(".//compounddef")
        if ns_def is None:
            continue

        for sec in ns_def.findall("sectiondef"):
            for m in sec.findall("memberdef"):
                if m.get("prot") not in ("public", None):
                    continue
                mname = m.findtext("name", "").strip()
                mkind = m.get("kind", "")
                if not mname:
                    continue
                # Skip class forward declarations that appear as members
                if mkind in ("class", "struct", "namespace"):
                    continue
                brief = text_of(m.find("briefdescription")).strip()
                brief = brief.replace("|", "\\|")
                members[mname].append((ns_name, mkind, brief))

    sorted_members = sorted(members.items(), key=lambda x: x[0].lower())

    total = sum(len(locs) for locs in members.values())
    lines: List[str] = [
        "---",
        "id: namespace-members",
        'title: "Namespace Members"',
        "sidebar_label: Namespace Members",
        "sidebar_position: 6",
        "---",
        "",
        "# Namespace Members",
        "",
        f"Index of {total} namespace-level symbols (functions, typedefs, "
        "enums, variables) across all public namespaces.",
        "",
    ]

    if not sorted_members:
        lines.append("_No namespace-level members found._")
        lines.append("")
    else:
        for mname, locations in sorted_members:
            for ns, mkind, brief in sorted(locations, key=lambda x: x[0]):
                kind_badge = {"function": "fn", "variable": "var",
                              "typedef": "type", "enum": "enum",
                              "enumvalue": "val"}.get(mkind, mkind)
                ns_link = _module_link(out_dir, ns, ns)
                # Escape bare <>{} so MDX doesn't parse them as JSX
                safe_name = mname.replace("<", "&lt;").replace(">", "&gt;").replace("{", "\\{").replace("}", "\\}")
                safe_brief = brief.replace("<", "&lt;").replace(">", "&gt;").replace("{", "\\{").replace("}", "\\}")
                brief_str = f" — {safe_brief}" if safe_brief else ""
                lines.append(
                    f"- **{safe_name}** `[{kind_badge}]` in {ns_link}{brief_str}"
                )
        lines.append("")

    out_file = out_dir / "namespace-members.mdx"
    out_file.write_text("\n".join(lines), encoding="utf-8")
    LOG.info("generated namespace members index %s", out_file)
    return out_file


def generate_sidebar_fragment(sidebar_out: Path,
                              out_dir: Path,
                              repo_root: Path) -> None:
    groups: Dict[str, List[dict]] = defaultdict(list)
    for entry in _REGISTRY["classes"]:
        if not entry.get("documented", False):
            continue
        groups[entry["module"]].append(entry)
    for ents in groups.values():
        ents.sort(key=lambda e: (e.get("sidebar_position", 999), e["name"]))

    # Module order from JSON insertion order
    mod_items = sorted(
        ((k, v) for k, v in _MODULES.items() if k in groups),
        key=lambda kv: kv[1].get("sidebar_position", 999),
    )

    categories: List[str] = []
    missing_mdx: List[str] = []
    for mod_name, mod in mod_items:
        items = []
        dir_slug = mod.get('dir_slug', mod_name)
        # Generate the per-library landing page first so it can be
        # added as the first item / category link.
        overview_path = generate_library_overview(mod_name, mod, out_dir, repo_root)
        for entry in groups[mod_name]:
            # Facade classes whose bare slug matches the library folder
            # (e.g. ``mne::Fiff`` under ``fiff``) are disambiguated
            # with a ``-class`` suffix so they get their own route and
            # do not collide with the library ``index.mdx`` overview.
            slug = page_slug(entry["name"], dir_slug)
            mdx_path = out_dir / dir_slug / f"{slug}.mdx"
            if not mdx_path.exists():
                missing_mdx.append(f"{entry['name']} (expected {mdx_path})")
                continue
            items.append(f"        'api/{dir_slug}/{slug}'")
        if not items:
            continue
        label_json = json.dumps(_short_module_label(mod, mod_name),
                                ensure_ascii=False)
        overview_id = (
            f"api/{dir_slug}/index" if overview_path is not None else None
        )
        category_lines = [
            "    {",
            "      type: 'category',",
            f"      label: {label_json},",
            "      collapsible: true,",
            "      collapsed: true,",
        ]
        if overview_id:
            category_lines.append(
                f"      link: {{type: 'doc', id: '{overview_id}'}},"
            )
        category_lines.append("      items: [")
        category_lines.append(",\n".join(items))
        category_lines.append("      ],")
        category_lines.append("    }")
        categories.append("\n".join(category_lines))

    if missing_mdx:
        raise SystemExit(
            "ERROR: sidebar generation aborted — "
            f"{len(missing_mdx)} registered class(es) have no generated MDX page. "
            "Every entry in api_registry.json with documented=true must produce "
            "an MDX file (i.e. Doxygen must emit XML for it). Fix the missing "
            "documentation or set documented=false in the registry:\n  - "
            + "\n  - ".join(sorted(missing_mdx))
        )

    body = (
        "// Auto-generated by scripts/doxy2mdx/doxy2mdx.py — do not edit by hand.\n"
        "// Regenerate with `python scripts/doxy2mdx/doxy2mdx.py "
        "--generate-sidebars ...`\n\n"
        "import type {SidebarsConfig} from '@docusaurus/plugin-content-docs';\n\n"
        "const apiSidebar: SidebarsConfig['apiSidebar'] = [\n"
        "    {\n"
        "      type: 'category',\n"
        "      label: 'Overview',\n"
        "      collapsible: true,\n"
        "      collapsed: false,\n"
        "      link: {type: 'doc', id: 'api/index'},\n"
        "      items: [\n"
        "        'api/namespaces',\n"
        "        'api/classes',\n"
        "        'api/files',\n"
        "        'api/hierarchy',\n"
        "        'api/class-members',\n"
        "        'api/namespace-members',\n"
        "      ],\n"
        "    },\n"
        + ",\n".join(categories) + "\n"
        "];\n\n"
        "export default apiSidebar;\n"
    )
    sidebar_out.parent.mkdir(parents=True, exist_ok=True)
    sidebar_out.write_text(body, encoding="utf-8")
    LOG.info("generated sidebar fragment %s", sidebar_out)


# ---------------------------------------------------------------------------
# Discovery
# ---------------------------------------------------------------------------

def _is_excluded_namespace(qualified: str) -> bool:
    namespace = qualified.rpartition("::")[0]
    return any(namespace == ns or namespace.startswith(ns + "::") for ns in _EXCLUDED_NAMESPACES)


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--xml-dir", required=True, type=Path)
    parser.add_argument("--out-dir", required=True, type=Path)
    parser.add_argument("--registry", required=True, type=Path)
    parser.add_argument("--generate-sidebars", action="store_true")
    parser.add_argument("--sidebar-out", type=Path, default=None,
                        help="Override sidebar fragment path (default: "
                             "<out-dir>/../../sidebars.api.generated.ts).")
    parser.add_argument("--classes", default=None,
                        help="Comma-separated list of qualified names to filter to.")
    parser.add_argument("--repo-root", type=Path, default=None,
                        help="Repository root for SPDX header scraping "
                             "(default: parent of --registry).")
    parser.add_argument("--strict", action="store_true",
                        help="Treat unregistered public classes as a fatal error.")
    parser.add_argument("-v", "--verbose", action="store_true")
    args = parser.parse_args(argv)

    logging.basicConfig(
        level=logging.DEBUG if args.verbose else logging.INFO,
        format="%(levelname)s %(name)s: %(message)s",
    )

    global _EXAMPLES_DIR
    _load_registry(args.registry)
    _build_xref_map(args.xml_dir)
    repo_root = (args.repo_root or args.registry.resolve().parent.parent).resolve()
    _EXAMPLES_DIR = repo_root / "src" / "examples"
    _SNIPPET_ERRORS.clear()

    if not args.xml_dir.exists():
        LOG.error("XML directory not found: %s", args.xml_dir)
        return 2

    only: Optional[set] = None
    if args.classes:
        only = {c.strip() for c in args.classes.split(",") if c.strip()}

    index_path = args.xml_dir / "index.xml"
    if not index_path.exists():
        LOG.error("Doxygen index.xml not found at %s", index_path)
        return 2

    index_tree = ET.parse(index_path)
    index_root = index_tree.getroot()
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from audit_registry import EXCLUSIONS, exclusion_for, load_exclusions
    exclusions = load_exclusions(EXCLUSIONS)

    found_qualified: set = set()
    generated: List[Path] = []
    warnings = 0
    type_names = {c.findtext("name", "").strip() for c in index_root.findall("compound")
                  if c.get("kind") in ("class", "struct")}

    for compound in index_root.findall("compound"):
        if compound.get("kind") not in ("class", "struct"):
            continue
        name = compound.findtext("name", "").strip()
        if not name or "::" in name and name.rsplit("::", 1)[0] in type_names:
            continue
        if only is not None and name not in only:
            continue
        if _is_excluded_namespace(name):
            continue
        if "internal" in name.lower() or "::detail::" in name:
            continue

        reg_entry = module_for(name)
        if reg_entry is None:
            location = ET.parse(args.xml_dir / f"{compound.get('refid')}.xml").getroot().find(".//location")
            if exclusion_for(name, location.get("file", "") if location is not None else "", exclusions):
                continue
            LOG.warning("class %s found in XML but NOT registered in api_registry.json",
                        name)
            warnings += 1
            continue
        if reg_entry.get("kind", "class") != "class":
            # Registered as a non-class kind (module/namespace); handled below.
            continue
        if not reg_entry.get("documented", True):
            LOG.info("skipping %s (documented=false in registry)", name)
            continue

        found_qualified.add(reg_entry["name"])

        refid = compound.get("refid")
        xml_file = args.xml_dir / f"{refid}.xml"
        if not xml_file.exists():
            LOG.warning("XML file %s missing for %s", xml_file, name)
            warnings += 1
            continue

        tree = ET.parse(xml_file)
        compounddef = tree.find(".//compounddef")
        if compounddef is None:
            continue

        path = generate_class_mdx(compounddef, name, args.out_dir, reg_entry, repo_root)
        generated.append(path)

    # --- Module entries (header full of free functions) -------------------
    # Map header basename -> file-compound refid from index.xml.
    file_refid_by_basename: Dict[str, str] = {}
    for compound in index_root.findall("compound"):
        if compound.get("kind") != "file":
            continue
        fname = compound.findtext("name", "").strip()
        if fname:
            file_refid_by_basename[fname] = compound.get("refid", "")

    for entry in _REGISTRY["classes"]:
        if entry.get("kind", "class") != "module":
            continue
        if not entry.get("documented", False):
            continue
        if only is not None and entry["name"] not in only:
            continue
        header_rel = entry.get("header", "")
        basename = Path(header_rel).name
        refid = file_refid_by_basename.get(basename, "")
        if not refid:
            LOG.warning("module %s: no Doxygen file compound for header %s",
                        entry["name"], header_rel)
            warnings += 1
            continue
        xml_file = args.xml_dir / f"{refid}.xml"
        if not xml_file.exists():
            LOG.warning("module %s: missing XML %s", entry["name"], xml_file)
            warnings += 1
            continue
        tree = ET.parse(xml_file)
        file_def = tree.find(".//compounddef")
        if file_def is None:
            continue
        found_qualified.add(entry["name"])
        path = generate_module_mdx(args.xml_dir, file_def, entry, args.out_dir, repo_root)
        generated.append(path)

    # Reverse check: registered with documented:true but never seen in XML.
    missing: List[str] = []
    for entry in _REGISTRY["classes"]:
        if not entry.get("documented", False):
            continue
        if only is not None:
            continue
        if entry["name"] not in found_qualified:
            missing.append(entry["name"])
    if missing and only is None:
        msg = ("registered classes with documented=true not found in "
               "Doxygen XML: " + ", ".join(sorted(missing)))
        if args.strict:
            raise SystemExit(f"ERROR: {msg}")
        LOG.warning(msg)
        warnings += 1

    LOG.info("generated %d MDX page(s)", len(generated))

    # --- Global index pages (namespace list, class list, file list, etc.) ---
    if only is None:
        generate_namespace_list(args.xml_dir, args.out_dir)
        generate_class_list(args.out_dir)
        generate_file_list(args.xml_dir, args.out_dir)
        generate_class_hierarchy(args.xml_dir, args.out_dir)
        generate_class_members_index(args.xml_dir, args.out_dir)
        generate_namespace_members_index(args.xml_dir, args.out_dir)

    # --- Example coverage report (warnings only, never fatal) -----------
    if only is None:
        no_example = [
            e["name"] for e in _REGISTRY["classes"]
            if e.get("documented", False) and not e.get("example")
        ]
        has_example = [
            e["name"] for e in _REGISTRY["classes"]
            if e.get("documented", False) and e.get("example")
        ]
        total_doc = len(no_example) + len(has_example)
        if no_example:
            LOG.warning(
                "example coverage: %d/%d documented classes have an example "
                "(%d without):",
                len(has_example), total_doc, len(no_example),
            )
            for n in sorted(no_example):
                LOG.warning("  no example: %s", n)
        else:
            LOG.info("example coverage: %d/%d (100%%)", len(has_example), total_doc)

    if args.generate_sidebars:
        if args.sidebar_out:
            sidebar_out = args.sidebar_out
        else:
            sidebar_out = args.out_dir.resolve().parent.parent / "sidebars.api.generated.ts"
        generate_sidebar_fragment(sidebar_out, args.out_dir, repo_root)

    if _SNIPPET_ERRORS:
        raise SystemExit(
            f"ERROR: {len(_SNIPPET_ERRORS)} @snippet problem(s); example code "
            "must render from a verified named region:\n  - "
            + "\n  - ".join(_SNIPPET_ERRORS)
        )

    if _FILES_WITHOUT_AUTHOR:
        raise SystemExit(
            "ERROR: every source file must declare at least one author "
            "(SPDX-style ``* Name <email>`` line or an @author Doxygen "
            f"tag).  {len(_FILES_WITHOUT_AUTHOR)} file(s) had none:\n  - "
            + "\n  - ".join(sorted(_FILES_WITHOUT_AUTHOR))
        )

    if args.strict and warnings:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
