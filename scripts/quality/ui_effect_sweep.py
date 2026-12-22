#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    UI effect sweep: change every control of an application and flag those without a visible effect or a reason.
"""Change every control of an MNE-CPP application one by one and flag those that do nothing visible without a reason.

The sweep starts an application with its window and its control channel (``--control``; with ``--backend sdl``, the
default, on SDL's ``dummy`` video driver, which runs the window's frame loop and animations off screen, unless
``--visible``), brings it into a defined state (``analyze.sample.open``, ``browse.sample.open``, a
replay session in MNE Scan, ...) and lists every control the person can use (``ui.controls.list``): the fields of
the forms of the panels in the dock (the step's, the application's, ``panel:<id>``) and of the inspector's forms (e.g.
MNE Analyze's view: layers, surfaces, colour map), each tile's view kinds, quick controls and overflow menu and, with ``--commands``, the palette's commands
(``ui.commands``). For each control it

1. draws every shown tile (``ui.screenshot``, the real software render path) and reads the window (``ui.inspect``),
2. changes the control as the person does (``ui.controls.set``: toggles a bool, steps a number, picks each option,
   presses a button; ``ui.invoke`` for a command),
3. draws and reads again and compares: the pixels of the tiles (outside what changes by itself, measured on two
   drawings of the unchanged window), what the tiles report (``ui.inspect``), toasts and dialogs,
4. sets the control back (and checks the window is as before; else undoes or starts the application again).

A control is **flagged** when the person would see nothing happen and the window gives no reason:

* ``no_effect``: neither the pixels nor anything the window reports changed;
* ``state_not_shown``: what the tiles report changed, their pixels did not (e.g. a layer switched on without data);
* ``view_unchanged``: a view control (inspector, tile) changed only its own value;
* ``disabled_without_reason``: the control is disabled and says not why;
* ``wheel_moves_fixed_content``: the wheel over an inspector section moved or zoomed the section's content in its place
  (``ui.wheel``) instead of scrolling the inspector; a section has a fixed layout and only the inspector scrolls.

* ``scroll_gap``: the step's panel or the inspector scrolled to an end shows an empty gap before its first or after its
  last item (the scroll range is not content height minus view height);
* ``scroll_does_not_return``: scrolled to the end and back to the top, it does not look as it did;
* ``tile_lost``: a tile hidden (``ui.tiles.hide``) cannot be brought back with its entry of View › Tiles;
* ``duplicate_name``: two different elements of the window (tiles, panels, tabs of the dock, rail entries, steps, menu
  entries, commands) carry the same name.
* ``menu_missing``: a standard menu is missing (File, View, Window, Help; Edit where the window undoes);
* ``menu_not_a_command``: a menu entry runs nothing the window knows as a command (``ui.commands``, the registry or the
  window's own vocabularies: ``arrange.*``, ``step.*``, ``rail.*``, ``panel.*``, ``tool.*``, ``dock.*``), so neither the palette nor an agent
  reaches it;
* ``shortcut_clash``: two menu entries show the same shortcut.

Every tool of the palette (``ui.controls.list``'s ``tools``) is chosen as the person does: it must become the active
tool (else ``no_effect``); the options of the active tool in the context bar (``context``) are swept as parameters,
which act when the tool is used.

Every step and every tab of the dock (``ui.controls.list``'s ``dock``) is gone to as the person does, and what it shows is
swept.

Over every inspector section, the step's panel and every tile the sweep also turns the wheel one notch down and back up
and reports who took it: what holds it (``wheel_scrolls_container``), the view itself (``wheel_used``: a tile zooms
or scrolls its traces, a long panel scrolls; ``wheel_steps_value``: a number field under the pointer stepped) or
nothing (``wheel_ignored``).

Not flagged: a visible change, a toast or dialog, a disabled control with a reason (``reason`` of
``ui.controls.list``, shown under it), a parameter of a button in the same form (``parameter``: it acts when the
button is pressed), and controls that are not swept (free text, paths, colours, buttons and commands that open file
dialogs, write files, quit or record; ``skipped``).

The applications never see the shared sample data (``--sample``, e.g. resources/data/MNE-sample-data): they work on
the sweep's own copy in ``<out>/data`` (cloned once where the file system clones files, else copied, the large files
linked), so what a button writes - a head surface into bem/, a morphed estimate, an anonymized file - lands there.
After each application the sweep checks that no file of the shared data was written, made or removed and fails
loudly (exit code 3) if one was. The applications also get a home of their own (``<out>/home``), so a login item or
the settings of other programs they write stay there, and controls that act beyond the application (MNE Launcher's
background mode, updates and agents) are not changed.

Reports go to ``--out``: ``<app>.json`` (every trial), ``<app>.md`` (counts, the flagged controls with before/after
images of the tiles under ``<app>/``) and ``summary.md``.

Usage
-----
    python3 scripts/quality/ui_effect_sweep.py --bin out/Release/bin --out build/sweep --app analyze
    python3 scripts/quality/ui_effect_sweep.py --bin out/Release/bin --out build/sweep --app all --commands
    python3 scripts/quality/ui_effect_sweep.py --bin out/Release/bin --out build/sweep --app analyze --reduced --strict
    python3 scripts/quality/ui_effect_sweep.py --out build/sweep --summarize

``--reduced`` sweeps a short profile per application (MNE Analyze: the layers of the view; MNE Browse: the panel of
one step; each with the wheel, scroll, View › Tiles and name checks), as the CTest ``test_ui_effect_sweep`` does on
every push (about 3 minutes); the full sweep of every application runs in the nightly (UISweep in staging.yml).
``--strict`` makes a flagged control fail the run.

Exit codes
----------
    0   the sweep ran (with --strict: and flagged nothing)
    1   with --strict: a control was flagged
    2   the sweep could not run (no application, no sample data, the application did not answer)
    3   a file of the shared sample data (--sample) was written, made or removed: the applications work on the sweep's
        own copy (<out>/data, cloned or copied once), so this must never happen
"""

from __future__ import annotations

import argparse
import base64
import json
import os
import re
import shutil
import signal
import socket
import struct
import subprocess
import sys
import time
import traceback
import zlib
from dataclasses import asdict, dataclass, field
from pathlib import Path
from typing import Any, Callable, Dict, Iterable, List, Optional, Sequence, Tuple

try:  # numpy makes the pixel comparison fast; the sweep runs without it
    import numpy as np
except ImportError:  # pragma: no cover - exercised where numpy is missing
    np = None

REPO = Path(__file__).resolve().parents[2]
SAMPLE = REPO / "resources" / "data" / "MNE-sample-data"

# A pixel differs when a channel moves by more than this; a drawing changed when this many pixels differ
PIXEL_TOLERANCE = 8
MIN_CHANGED_PIXELS = 24

# Outcomes of one trial; the flagged ones are listed first in the reports
FLAGGED = ("no_effect", "state_not_shown", "view_unchanged", "disabled_without_reason", "wheel_moves_fixed_content", "scroll_gap", "scroll_does_not_return",
           "tile_lost", "duplicate_name", "menu_missing", "menu_not_a_command", "shortcut_clash")
EXPLAINED = ("visible", "feedback", "dialog", "disabled_with_reason", "parameter", "hidden", "skipped", "refused", "failed", "wheel_scrolls_container",
             "wheel_used", "wheel_steps_value", "wheel_ignored", "scroll_ends", "scroll_fits", "tile_comes_back", "names_unique", "same_as_shown", "menus_complete")

# Labels of buttons and commands the sweep does not press: file dialogs, writing, quitting, recording, network
UNSAFE_WORDS = re.compile(r"(\u2026|\.\.\.|\b(open|save|export|import|browse|choose|load|write|delete|remove|quit|exit|close|record|"
                          r"download|upload|install|update|connect|disconnect|anonymi[sz]e|restart|reset all|print|report|send|"
                          r"grant|revoke|clear history|forget)(s|es|ed|ing)?\b|\bto the file\b)", re.IGNORECASE)
UNSAFE_IDS = re.compile(r"(^|[._:])(open|save|export|import|quit|exit|close|record|write|delete|remove|download|upload|install|"
                        r"update|connect|disconnect|grant|revoke|restart|drop|browse|choose|print|palette|anonymize|run_all|handover|launch|start)"
                        r"($|[._:])", re.IGNORECASE)


# ======================================================================================================================
# Images
# ======================================================================================================================

@dataclass
class Image:
    """An RGB image: rows of width * 3 bytes."""

    width: int
    height: int
    rgb: bytes

    def pixel(self, x: int, y: int) -> Tuple[int, int, int]:
        offset = (y * self.width + x) * 3
        return self.rgb[offset], self.rgb[offset + 1], self.rgb[offset + 2]


def _paeth(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    return b if pb <= pc else c


def _unfilter_row(kind: int, row: bytearray, previous: bytes, bpp: int) -> bytearray:
    if kind == 0:
        return row
    if kind == 2:
        if np is not None:
            return bytearray(((np.frombuffer(bytes(row), np.uint8).astype(np.uint16) + np.frombuffer(previous, np.uint8)) & 0xFF).astype(np.uint8).tobytes())
        return bytearray((row[i] + previous[i]) & 0xFF for i in range(len(row)))
    if kind == 1 and np is not None:
        # Each channel is the running sum of its differences
        values = np.frombuffer(bytes(row), np.uint8).reshape(-1, bpp).astype(np.uint32)
        return bytearray((np.cumsum(values, axis=0) & 0xFF).astype(np.uint8).tobytes())
    out = bytearray(row)
    for i in range(len(out)):
        left = out[i - bpp] if i >= bpp else 0
        up = previous[i]
        upper_left = previous[i - bpp] if i >= bpp else 0
        if kind == 1:
            out[i] = (out[i] + left) & 0xFF
        elif kind == 3:
            out[i] = (out[i] + ((left + up) >> 1)) & 0xFF
        elif kind == 4:
            out[i] = (out[i] + _paeth(left, up, upper_left)) & 0xFF
        else:
            raise ValueError(f"unknown PNG filter {kind}")
    return out


def decode_png(data: bytes) -> Image:
    """Decodes an 8-bit RGB or RGBA PNG without interlacing, as mne_viz writes them, to RGB."""
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG file")
    offset = 8
    width = height = color = 0
    compressed = bytearray()
    while offset < len(data):
        (length,) = struct.unpack(">I", data[offset:offset + 4])
        kind = data[offset + 4:offset + 8]
        chunk = data[offset + 8:offset + 8 + length]
        offset += 12 + length
        if kind == b"IHDR":
            width, height, depth, color, _, _, interlace = struct.unpack(">IIBBBBB", chunk)
            if depth != 8 or color not in (2, 6) or interlace != 0:
                raise ValueError(f"unsupported PNG: depth {depth}, colour type {color}, interlace {interlace}")
        elif kind == b"IDAT":
            compressed += chunk
        elif kind == b"IEND":
            break
    bpp = 3 if color == 2 else 4
    stride = width * bpp
    raw = zlib.decompress(bytes(compressed))
    previous = bytes(stride)
    rows = []
    for y in range(height):
        start = y * (stride + 1)
        row = _unfilter_row(raw[start], bytearray(raw[start + 1:start + 1 + stride]), previous, bpp)
        previous = bytes(row)
        rows.append(previous)
    pixels = b"".join(rows)
    if bpp == 4:
        if np is not None:
            pixels = np.frombuffer(pixels, np.uint8).reshape(-1, 4)[:, :3].tobytes()
        else:
            pixels = bytes(b for i, b in enumerate(pixels) if i % 4 != 3)
    return Image(width, height, pixels)


def encode_png(image: Image) -> bytes:
    """Encodes an RGB image as PNG (filter None per row)."""
    stride = image.width * 3
    raw = b"".join(b"\x00" + image.rgb[y * stride:(y + 1) * stride] for y in range(image.height))

    def chunk(kind: bytes, payload: bytes) -> bytes:
        return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF)

    header = struct.pack(">IIBBBBB", image.width, image.height, 8, 2, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b"")


def read_png(path: Path) -> Image:
    return decode_png(path.read_bytes())


def write_png(path: Path, image: Image) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(encode_png(image))


@dataclass
class Difference:
    """How two drawings of a tile differ."""

    changed: int = 0                                   # pixels that differ outside the mask
    total: int = 0                                     # pixels compared
    box: Optional[Tuple[int, int, int, int]] = None    # x0, y0, x1, y1 (exclusive) of the changed pixels
    resized: bool = False                              # the drawings differ in size

    @property
    def visible(self) -> bool:
        return self.resized or self.changed >= MIN_CHANGED_PIXELS

    @property
    def fraction(self) -> float:
        return self.changed / self.total if self.total else 0.0


def changed_mask(a: Image, b: Image, tolerance: int = PIXEL_TOLERANCE) -> Optional[List[bool]]:
    """@return Per pixel whether @p a and @p b differ by more than @p tolerance in a channel; None if their sizes differ."""
    if (a.width, a.height) != (b.width, b.height):
        return None
    if np is not None:
        first = np.frombuffer(a.rgb, np.uint8).reshape(-1, 3).astype(np.int16)
        second = np.frombuffer(b.rgb, np.uint8).reshape(-1, 3).astype(np.int16)
        return (np.abs(first - second).max(axis=1) > tolerance).tolist()
    return [max(abs(a.rgb[i] - b.rgb[i]), abs(a.rgb[i + 1] - b.rgb[i + 1]), abs(a.rgb[i + 2] - b.rgb[i + 2])) > tolerance for i in range(0, len(a.rgb), 3)]


def compare(before: Image, after: Image, dynamic: Optional[Sequence[bool]] = None, tolerance: int = PIXEL_TOLERANCE) -> Difference:
    """Counts the pixels of @p after that differ from @p before, leaving out those @p dynamic marks (they change by
    themselves), and the box around them."""
    mask = changed_mask(before, after, tolerance)
    if mask is None:
        return Difference(resized=True, total=after.width * after.height, box=(0, 0, after.width, after.height))
    if dynamic is not None and len(dynamic) != len(mask):
        dynamic = None
    if np is not None:
        changed = np.array(mask, dtype=bool).reshape(after.height, after.width)
        if dynamic is not None:
            changed &= ~np.array(dynamic, dtype=bool).reshape(after.height, after.width)
        count = int(changed.sum())
        box = None
        if count:
            ys, xs = np.nonzero(changed)
            box = (int(xs.min()), int(ys.min()), int(xs.max()) + 1, int(ys.max()) + 1)
        return Difference(changed=count, total=len(mask), box=box)
    count = 0
    x0 = y0 = 1 << 30
    x1 = y1 = -1
    for index, differs in enumerate(mask):
        if not differs or (dynamic is not None and dynamic[index]):
            continue
        count += 1
        y, x = divmod(index, after.width)
        x0, y0, x1, y1 = min(x0, x), min(y0, y), max(x1, x + 1), max(y1, y + 1)
    return Difference(changed=count, total=len(mask), box=(x0, y0, x1, y1) if count else None)


def merge_masks(masks: Iterable[Optional[Sequence[bool]]]) -> Optional[List[bool]]:
    """@return The pixels any of @p masks marks; None if there is none."""
    merged: Optional[List[bool]] = None
    for mask in masks:
        if mask is None:
            continue
        merged = list(mask) if merged is None or len(merged) != len(mask) else [a or b for a, b in zip(merged, mask)]
    return merged


def crop(image: Image, box: Tuple[int, int, int, int], margin: int = 16) -> Image:
    """@return The part of @p image in @p box, with a margin, clipped to the image."""
    x0, y0 = max(0, box[0] - margin), max(0, box[1] - margin)
    x1, y1 = min(image.width, box[2] + margin), min(image.height, box[3] + margin)
    rows = [image.rgb[(y * image.width + x0) * 3:(y * image.width + x1) * 3] for y in range(y0, y1)]
    return Image(x1 - x0, y1 - y0, b"".join(rows))


# ======================================================================================================================
# What the window reports
# ======================================================================================================================

def flatten(value: Any, prefix: str = "") -> Dict[str, Any]:
    """@return Every leaf of a JSON value by its JSON pointer."""
    if isinstance(value, dict):
        out: Dict[str, Any] = {}
        for key, item in value.items():
            out.update(flatten(item, f"{prefix}/{key}"))
        return out
    if isinstance(value, list):
        out = {}
        for index, item in enumerate(value):
            out.update(flatten(item, f"{prefix}/{index}"))
        if not value:
            out[prefix] = []
        return out
    return {prefix: value}


# What the window reports about itself and not about what it shows: left out of the comparison of states
REPORTED_ELSEWHERE = re.compile(r"^/(history|control|session|focused|palette_open|menu_open|theme|title|host|layout|form|toast_titles)(/|$)")


def shown_state(inspected: Dict[str, Any]) -> Dict[str, Any]:
    """@return What the window reports about what it shows: its tiles and the application's state, flattened."""
    return {path: value for path, value in flatten(inspected).items() if not REPORTED_ELSEWHERE.match(path) and not path.startswith("/toasts")
            and not path.startswith("/dialog")}


def state_changes(before: Dict[str, Any], after: Dict[str, Any], volatile: Iterable[str] = ()) -> List[str]:
    """@return The paths whose values differ between two flattened states, leaving out @p volatile ones."""
    skip = set(volatile)
    paths = sorted(set(before) | set(after))
    return [path for path in paths if path not in skip and before.get(path) != after.get(path)]


# ======================================================================================================================
# Controls and trials
# ======================================================================================================================

@dataclass
class Trial:
    """One change of one control and what it did."""

    app: str
    state: str
    surface: str
    key: str
    label: str
    kind: str
    group: str = ""
    change: str = ""
    outcome: str = ""
    detail: str = ""
    reason: str = ""
    pixels: int = 0
    tiles_changed: List[str] = field(default_factory=list)
    state_changed: List[str] = field(default_factory=list)
    toast: str = ""
    images: Dict[str, str] = field(default_factory=dict)

    @property
    def flagged(self) -> bool:
        return self.outcome in FLAGGED


def is_view_surface(surface: str) -> bool:
    """@return Whether the controls of a surface are there for the view: the inspector's forms and the tiles."""
    return surface.startswith("inspector:") or surface.startswith("tile:")


def unsafe(control: Dict[str, Any]) -> bool:
    """@return Whether pressing a button, a menu entry or a command could open a file dialog, write, quit or record."""
    return bool(UNSAFE_WORDS.search(control.get("label", "")) or UNSAFE_IDS.search(control.get("key", "")))


def shown_as(control: Dict[str, Any], value: Any) -> str:
    """@return The label of a choice's current value when it says that it stands for @p value, e.g. "auto (hot)" for
    "hot"; picking that value changes nothing visible, and the window said so. Empty otherwise."""
    if control.get("kind") != "choice" or not isinstance(value, str):
        return ""
    label = next((choice.get("label", "") for choice in control.get("choices", []) if choice.get("value") == control.get("value")), "")
    return label if f"({value})" in label else ""


def changes_of(control: Dict[str, Any]) -> List[Tuple[str, Any, Any]]:
    """@return The changes the sweep makes to a control, each as (description, value, value that sets it back); a
    value of None presses a button, a menu entry or a toggle of a tile."""
    kind = control.get("kind")
    value = control.get("value")
    if kind == "bool":
        return [(f"{value} -> {not value}", not value, value)]
    if kind in ("int", "double"):
        step = control.get("step") or 1
        low, high = control.get("minimum", float("-inf")), control.get("maximum", float("inf"))
        target = value + step if value + step <= high else value - step
        if target < low or target == value:
            return []
        if kind == "int":
            target = int(round(target))
        return [(f"{value} -> {target}", target, value)]
    if kind in ("choice", "view_kind", "quick_choice"):
        return [(f"{value} -> {choice['value']}", choice["value"], value) for choice in control.get("choices", []) if choice["value"] != value]
    if kind == "stepper":
        return [("+1 step", "inc", "dec"), ("-1 step", "dec", "inc")]
    if kind == "toggle":
        return [(f"{value} -> {not value}", None, None)]
    if kind in ("action", "menu", "quick_action", "command"):
        return [("press", None, None)]
    return []


def classify(control: Dict[str, Any], surface: str, difference_pixels: int, tiles_changed: Sequence[str], reported: Sequence[str],
             value_changed: bool, toast: str, dialog: bool, form_has_action: bool) -> Tuple[str, str]:
    """@return The outcome of a trial and its detail, from what changed."""
    if tiles_changed:
        return "visible", f"{difference_pixels} pixels changed in {', '.join(tiles_changed)}"
    if dialog:
        return "dialog", "a dialog opened"
    if toast:
        return "feedback", f"toast: {toast}"
    if reported and any(re.search(r"/(badge|status_text|short_badge)$", path) for path in reported):
        return "visible", "a tile's header changed (" + ", ".join(path for path in reported if re.search(r"/(badge|status_text|short_badge)$", path))[:120] + ")"
    if reported and all(path.startswith("/state/job/") or path == "/state/job" for path in reported):
        return "feedback", "a job started: the panel shows its progress"
    if reported:
        return "state_not_shown", "the window reports a change (" + ", ".join(reported[:4]) + ("" if len(reported) <= 4 else ", ...") + ") but the tiles look the same"
    kind = control.get("kind")
    if value_changed and kind not in ("action", "menu", "quick_action", "command"):
        # An option of the active tool in the context bar acts when the tool is used, e.g. the label of the next annotation
        if surface == "context":
            return "parameter", "an option of the active tool: it acts when the tool is used"
        if not is_view_surface(surface) and form_has_action:
            return "parameter", "changes a parameter of a button of the panel"
        return "view_unchanged", "only the control's own value changed; the tiles look the same"
    return "no_effect", "nothing the window shows or reports changed"


# A side panel changed by its own button when this many pixels, or rows this tall, changed (more than a focus ring)
PANEL_CHANGE_PIXELS = 2000
PANEL_CHANGE_HEIGHT = 60

# An end of a scrolled panel may keep this much empty room (its padding) before its first or after its last item
MAX_SCROLL_GAP = 40


def empty_rows(image: Image, from_bottom: bool, tolerance: int = PIXEL_TOLERANCE) -> int:
    """@return How many rows at the top (or bottom) of @p image are of one colour, the colour of the first such row."""
    count = 0
    reference: Optional[Tuple[int, int, int]] = None
    rows = range(image.height - 1, -1, -1) if from_bottom else range(image.height)
    for y in rows:
        row = image.rgb[y * image.width * 3:(y + 1) * image.width * 3]
        first = (row[0], row[1], row[2]) if reference is None else reference
        if any(abs(row[i + c] - first[c]) > tolerance for i in range(0, len(row), 3) for c in range(3)):
            break
        reference = first
        count += 1
    return count


def judge_scroll(start: Image, end: Image, back: Image) -> Tuple[str, str]:
    """@return The outcome of scrolling a panel from @p start (at its top) to its end and @p back to the top."""
    if not compare(start, end).visible or empty_rows(start, True) > MAX_SCROLL_GAP:
        return "scroll_fits", "its content fits: nothing scrolls"
    top_gap = empty_rows(back, False) - empty_rows(start, False)
    bottom_gap = empty_rows(end, True)
    if bottom_gap > MAX_SCROLL_GAP and bottom_gap < end.height:
        return "scroll_gap", f"scrolled to the end, {bottom_gap} px stay empty below the last item"
    if top_gap > MAX_SCROLL_GAP // 2:
        return "scroll_gap", f"scrolled back to the top, {top_gap} px more stay empty above the first item"
    if compare(start, back).visible:
        return "scroll_does_not_return", "scrolled to the end and back, it does not look as before"
    return "scroll_ends", f"scrolls from its first item to its last ({bottom_gap} px below the last)"


def menu_leaves(items: Sequence[Dict[str, Any]], path: str = "") -> List[Tuple[str, Dict[str, Any]]]:
    """@return Every entry of a menu tree that runs a command, with its path, e.g. ("View › Tiles", entry)."""
    leaves = []
    for item in items:
        if item.get("separator"):
            continue
        if item.get("children"):
            leaves += menu_leaves(item["children"], f"{path} \u203a {item.get('label', '')}" if path else item.get("label", ""))
        elif item.get("id"):
            leaves.append((path, item))
    return leaves


# The window's own vocabularies of commands besides the registry and the palette (WorkbenchShell, WindowLayout)
WINDOW_COMMAND_PREFIXES = ("arrange.", "step.", "rail.", "panel.", "tool.", "dock.")


def judge_menus(menus: Sequence[Dict[str, Any]], commands: Iterable[str]) -> List[Tuple[str, str, str]]:
    """@return What is wrong with a window's menu bar, as (outcome, key, detail): a standard menu missing, an entry that
    runs no command of @p commands (the ids of ``ui.commands`` and the registry), two entries with one shortcut."""
    known = set(commands)
    found: List[Tuple[str, str, str]] = []
    titles = [menu.get("label", "") for menu in menus]
    leaves = menu_leaves(menus)
    standard = ["File", "View", "Window", "Help"]
    # Undo and Redo belong in Edit
    if any(entry.get("id") in ("edit.undo", "edit.redo") for _, entry in leaves) or "Edit" in titles:
        standard.insert(1, "Edit")
    for title in standard:
        if title not in titles:
            found.append(("menu_missing", f"menu:{title}", f"no {title} menu; the menu bar has {', '.join(titles) or 'none'}"))
    shortcuts: Dict[str, str] = {}
    for path, entry in leaves:
        name = f"{path} › {entry.get('label', '')}"
        command = entry.get("id", "")
        if command not in known and not command.startswith(WINDOW_COMMAND_PREFIXES):
            found.append(("menu_not_a_command", f"menu:{command}", f"{name} runs '{command}', which is neither in ui.commands nor in the registry"))
        shortcut = entry.get("shortcut", "")
        if shortcut:
            if shortcut in shortcuts:
                found.append(("shortcut_clash", f"shortcut:{shortcut}", f"{shortcuts[shortcut]} and {name} both show {shortcut}"))
            else:
                shortcuts[shortcut] = name
    return found


def target_of(element: str) -> str:
    """@return What a tile, panel, rail entry, step, menu entry or command shows or does, so names of one thing agree."""
    # A rail entry named after a step opens that step's panel: both stand for the step
    panels = {"app.about": "place:help", "ui.inspector.toggle": "panel:inspector", "panel.inspector": "panel:inspector", "arrange.inspector": "panel:inspector",
              "ui.sidebar.toggle": "panel:side", "panel.side_panel": "panel:side", "arrange.side_panel": "panel:side",
              "dock.tab.step": "panel:side", "dock.show.step": "panel:side", "dock.tab.inspector": "panel:inspector", "dock.show.inspector": "panel:inspector",
              "panel.dock": "panel:dock", "ui.dock.toggle": "panel:dock"}
    if element in panels:
        return panels[element]
    # The tab of a panel in the dock, its entry in View › Panels and its rail entry show one panel
    for prefix, kind in (("arrange.tile.", "tile:"), ("rail.", "place:"), ("step.", "place:"), ("dock.tab.", "place:"), ("dock.show.", "place:")):
        if element.startswith(prefix):
            return kind + element[len(prefix):]
    return element


def dock_surface(panel: str) -> str:
    """@return The surface of ui.controls.list that a panel of the dock shows: "side" for the step's, the sections of
    the inspector, "panel:<id>" for the application's."""
    return {"step": "side", "inspector": "inspector:"}.get(panel, "panel:" + panel)


def is_place(target: str) -> bool:
    """@return Whether a target is something shown or gone to (a tile, a panel, a step), not an action."""
    return target.startswith(("tile:", "place:", "panel:"))


def duplicate_names(elements: Sequence[Tuple[str, str, str]]) -> Dict[str, List[str]]:
    """@return The names (lower case, without an ellipsis) that @p elements (kind, name, target) give to different
    things of one family - views and places (tiles, panels, steps, rail entries and their menu entries), or actions
    (commands of the palette and menu entries) - with the elements carrying them. A command may carry the name of the
    step it belongs to (\"Filter\" filters, in the step Filter); a tile and a step may not. Menu entries are read in
    their menu: File › Examples › fNIRS and View › Layout › fNIRS differ; a palette command, found by its name alone,
    differs from no other command or menu entry of that name."""
    def scope(kind: str) -> str:
        return kind[len("menu entry ("):-1] if kind.startswith("menu entry (") else ""

    groups: Dict[Tuple[bool, str], List[Tuple[str, str, str]]] = {}
    for kind, name, target in elements:
        key = name.replace("\u2026", "").replace("...", "").strip().lower()
        if key:
            groups.setdefault((is_place(target), key), []).append((kind, name, target))
    duplicates: Dict[str, List[str]] = {}
    for (place, key), members in sorted(groups.items(), key=lambda item: item[0][1]):
        clashing = set()
        for i, (kind_a, name_a, target_a) in enumerate(members):
            for kind_b, name_b, target_b in members[i + 1:]:
                same_place = place or kind_a == "command" or kind_b == "command" or scope(kind_a) == scope(kind_b)
                if target_a != target_b and same_place:
                    clashing.update({f"{kind_a} '{name_a}'", f"{kind_b} '{name_b}'"})
        if clashing:
            duplicates[key] = sorted(clashing)
    return duplicates


def judge_wheel(target: str, taken: str, moved: int, stepped: bool) -> Tuple[str, str]:
    """@return The outcome of a wheel notch over @p target and its detail: who took it (ui.wheel's taken_by), how many
    pixels of the target moved in its place and whether a value under the pointer stepped."""
    if taken == "container":
        return "wheel_scrolls_container", "what holds it scrolled"
    if stepped:
        return "wheel_steps_value", "a number field under the pointer stepped its value instead of scrolling"
    if taken == "target" and moved >= MIN_CHANGED_PIXELS:
        if target.startswith("inspector:"):
            return "wheel_moves_fixed_content", f"{moved} pixels of it moved in its place: a section must not scroll or zoom by itself"
        return "wheel_used", f"{moved} pixels of it moved in its place (it scrolls or zooms)"
    return "wheel_ignored", "nothing moved"


# ======================================================================================================================
# The application
# ======================================================================================================================

class SweepError(Exception):
    """The sweep cannot go on."""


class Application:
    """An application with its window, driven over its control channel as its operator."""

    def __init__(self, executable: Path, arguments: Sequence[str], settings: Path, visible: bool = False, timeout_s: float = 180.0, backend: str = "qt",
                 extra_environment: Optional[Dict[str, str]] = None):
        settings.mkdir(parents=True, exist_ok=True)
        self.settings = settings
        # Instance files of earlier runs name processes that are gone (their numbers may be taken by others since)
        for stale in (settings / "instances").glob("*.json"):
            stale.unlink()
        environment = dict(os.environ, MNE_CPP_SETTINGS_DIR=str(settings), MNE_CPP_UPDATE_CHECK="0", MNE_CPP_OPEN_URLS="0", **(extra_environment or {}))
        if not visible:
            environment.setdefault("QT_QPA_PLATFORM", "offscreen")
            environment.setdefault("SDL_VIDEODRIVER", "dummy")
        self.log_path = settings / f"{executable.stem}.log"
        self.log = open(self.log_path, "w", encoding="utf-8")
        command = [str(executable), "--backend", backend, "--control", "--size", "1600x1000", *arguments]
        self.process = subprocess.Popen(command, env=environment, stdout=self.log, stderr=subprocess.STDOUT)
        instance = None
        deadline = time.time() + timeout_s
        while instance is None and time.time() < deadline and self.process.poll() is None:
            for file in (settings / "instances").glob(f"*-{self.process.pid}.json"):
                try:
                    instance = json.loads(file.read_text(encoding="utf-8"))
                except (OSError, json.JSONDecodeError):
                    instance = None
            time.sleep(0.2)
        if instance is None:
            self.stop()
            raise SweepError(f"{executable.name} did not open its control channel; see {self.log_path}")
        self.socket = socket.create_connection((instance["host"], instance["port"]), timeout=900)
        self.stream = self.socket.makefile("rwb")
        self.number = 0
        self.call("control.hello", {"token": instance["token"], "client": {"name": "ui_effect_sweep.py", "kind": "operator"}})

    def call(self, method: str, params: Optional[Dict[str, Any]] = None) -> Any:
        """@return The result of a command; raises SweepError with the application's error."""
        self.number += 1
        message = {"jsonrpc": "2.0", "id": self.number, "method": method, "params": params or {}}
        self.stream.write((json.dumps(message) + "\n").encode("utf-8"))
        self.stream.flush()
        while True:
            line = self.stream.readline()
            if not line:
                raise SweepError(f"{method}: the application closed the control channel; see {self.log_path}")
            reply = json.loads(line)
            if reply.get("id") == self.number:
                if "error" in reply:
                    error = reply["error"]
                    data = error.get("data") if isinstance(error, dict) else None
                    raise SweepError(json.dumps(data if data else error))
                return reply.get("result")

    def try_call(self, method: str, params: Optional[Dict[str, Any]] = None) -> Tuple[Any, str]:
        try:
            return self.call(method, params), ""
        except SweepError as error:
            return None, str(error)

    def stop(self) -> None:
        if getattr(self, "process", None) is not None and self.process.poll() is None:
            try:
                if getattr(self, "stream", None) is not None:
                    self.try_call("app.quit", {})
                self.process.wait(timeout=30)
            except (subprocess.TimeoutExpired, OSError):
                pass
            if self.process.poll() is None:
                self.process.kill()
                self.process.wait(timeout=30)
        # Processes the application started that are still there, e.g. MNE Scan's acquisition service
        for file in (self.settings / "instances").glob("*.json") if getattr(self, "settings", None) else []:
            match = re.search(r"-(\d+)\.json$", file.name)
            if match and int(match.group(1)) != os.getpid():
                try:
                    os.kill(int(match.group(1)), signal.SIGTERM)
                except OSError:
                    pass
        if getattr(self, "socket", None) is not None:
            self.socket.close()
            self.socket = None
        if getattr(self, "log", None) is not None:
            self.log.close()
            self.log = None


# ======================================================================================================================
# Profiles: how each application is started and brought into its states
# ======================================================================================================================

Setup = List[Tuple[str, Dict[str, Any]]]


@dataclass
class SweepState:
    """A state of the application whose controls are swept, reached from the started application by its setup."""

    name: str
    setup: Setup
    surfaces: Optional[List[str]] = None       # the surfaces swept in the state itself ("inspector:view", "tile:" as prefix); None for all
    steps: Optional[List[str]] = None          # the workflow steps gone to ("step.<id>"), None for all
    rails: Optional[List[str]] = None          # the rail entries opened ("rail.<id>"), None for all
    step_surfaces: List[str] = field(default_factory=lambda: ["side", "tile:"])  # the surfaces swept in each step
    controls: Optional[List[str]] = None       # the controls swept in the state's own surfaces, by key prefix; None for all
    tools: Optional[List[str]] = None          # the tools of the palette chosen, with their options swept ("tool.<id>"), None for all


@dataclass
class Profile:
    program: str
    title: str
    arguments: List[str]
    states: List[SweepState]
    reduced: List[SweepState]
    requires: List[Path] = field(default_factory=list)
    skip: List[str] = field(default_factory=list)  # keys of controls that act beyond the application (login items, other programs' settings)


def invoke(command: str, wait_s: float = 900.0) -> Tuple[str, Dict[str, Any]]:
    return "ui.invoke", {"command": command, "wait_s": wait_s}


def profiles(sample: Path) -> Dict[str, Profile]:
    """The applications with their states, on the sample data in @p sample (the sweep's own copy, never the shared one)."""
    raw = sample / "MEG" / "sample" / "sample_audvis_raw.fif"
    analyze = [("analyze.sample.open", {"folder": str(sample)})]
    pial = [("analyze.view.surface", {"surface": "pial"})]
    browse = [("browse.open", {"file": str(raw)})]
    scan = [invoke("welcome.preset.replay")]
    inspect = [("ui.drop", {"files": [str(sample / "MEG" / "sample" / "sample_audvis-ave.fif"), str(raw)]})]
    return {
        # The sample opens on the inflated cortex; on the pial surface the layers in the head (helmet, sensors, BEM) show
        "analyze": Profile("mne_analyze", "MNE Analyze", [], [SweepState("sample", analyze), SweepState("sample on the pial surface", analyze + pial, ["inspector:view"], [], [])],
                           [SweepState("sample on the pial surface", analyze + pial, ["inspector:view"], [], [], controls=["layer:"], tools=["tool.label"])],
                           [sample / "MEG" / "sample" / "sample_audvis-ave.fif"]),
        "browse": Profile("mne_browse", "MNE Browse", [], [SweepState("sample", browse)],
                          [SweepState("sample", browse, [], ["step.ssp"], [], ["side"], tools=["tool.measure", "tool.annotate"])], [raw]),
        "scan": Profile("mne_scan", "MNE Scan", [], [SweepState("replay", scan)], [SweepState("replay", scan, [], [], None, ["side"])], [raw]),
        "inspect": Profile("mne_inspect", "MNE Inspect", [str(sample)], [SweepState("sample files", inspect)], [SweepState("sample files", inspect, [], [], None, ["side"])],
                           [sample]),
        "anonymize": Profile("mne_anonymize_gui", "MNE Anonymize", [str(raw)], [SweepState("sample raw", [])], [SweepState("sample raw", [], [], [], None, ["side"])], [raw]),
        # The controls of MNE Digitize are in the inspector of each step
        "digitize": Profile("mne_digitize", "MNE Digitize", [], [SweepState("demo", [], step_surfaces=["side", "tile:", "inspector:"])],
                            [SweepState("demo", [], [], [], None, ["side"])]),
        "launcher": Profile("mne_launcher_gui", "MNE Launcher", [], [SweepState("start", [])], [SweepState("start", [], [], [], None, ["side"])],
                            skip=["background", "metered", "install", "agents"]),
    }


# ======================================================================================================================
# The data: the applications work on a copy, the shared data must stay as it is
# ======================================================================================================================

def data_copy(source: Path, target: Path, small_bytes: int = 20 * 1024 * 1024) -> Path:
    """Gives the sweep its own copy of a data set at @p target, made once: cloned where the file system clones files
    (APFS, Btrfs, XFS), else its folders made, its files below @p small_bytes copied and the larger ones linked
    (read only by the applications). Whatever an application writes, e.g. a head surface into bem/ or an anonymized
    file next to its input, lands in the copy. @return @p target."""
    marker = target / ".ui_effect_sweep_copy"
    if marker.exists():
        return target
    real = source.resolve()
    target.parent.mkdir(parents=True, exist_ok=True)
    partial = target.with_name(target.name + ".partial")
    if partial.exists():
        shutil.rmtree(partial, ignore_errors=True)
    clone = ["cp", "-cR"] if sys.platform == "darwin" else ["cp", "-R", "--reflink=always"]
    try:
        cloned = sys.platform != "win32" and subprocess.run(clone + [str(real), str(partial)], capture_output=True).returncode == 0
    except OSError:
        cloned = False
    if not cloned:
        shutil.rmtree(partial, ignore_errors=True)
        for folder, _, files in os.walk(real):
            here = partial / Path(folder).relative_to(real)
            here.mkdir(parents=True, exist_ok=True)
            for name in files:
                original = Path(folder) / name
                if original.stat().st_size < small_bytes:
                    shutil.copy2(original, here / name)
                    continue
                # A link where the system allows one (Windows asks for a privilege), else a copy
                try:
                    os.symlink(original, here / name)
                except OSError:
                    shutil.copy2(original, here / name)
    if target.exists():
        shutil.rmtree(target, ignore_errors=True)
    partial.rename(target)
    marker.write_text("A copy of " + str(real) + " for scripts/quality/ui_effect_sweep.py; the applications may write here.\n", encoding="utf-8")
    return target


def snapshot(folder: Path) -> Dict[str, Tuple[int, int]]:
    """@return Every file under @p folder (followed through a link to it) with its size and modification time."""
    real = folder.resolve()
    files: Dict[str, Tuple[int, int]] = {}
    for root, _, names in os.walk(real):
        for name in names:
            path = Path(root) / name
            try:
                status = path.stat()
            except OSError:
                continue
            files[str(path.relative_to(real))] = (status.st_size, status.st_mtime_ns)
    return files


def data_changes(before: Dict[str, Tuple[int, int]], after: Dict[str, Tuple[int, int]]) -> List[str]:
    """@return The files written, made or removed between two snapshots, each with what happened."""
    changes = [f"written: {path}" for path in sorted(set(before) & set(after)) if before[path] != after[path]]
    changes += [f"made: {path}" for path in sorted(set(after) - set(before))]
    changes += [f"removed: {path}" for path in sorted(set(before) - set(after))]
    return changes


# ======================================================================================================================
# The sweep
# ======================================================================================================================

class Sweep:
    """Sweeps the controls of one application through its states."""

    def __init__(self, app: str, profile: Profile, executable: Path, out: Path, visible: bool, commands: bool, reduced: bool,
                 log: Callable[[str], None] = print, backend: str = "sdl", environment: Optional[Dict[str, str]] = None):
        self.app = app
        self.profile = profile
        self.executable = executable
        self.out = out
        self.visible = visible
        self.commands = commands
        self.reduced = reduced
        # Every line with the seconds since the sweep began, so a slow phase shows
        began = time.monotonic()
        self.log = lambda line: log(f"{time.monotonic() - began:7.1f}s {line}")
        self.backend = backend
        self.environment = environment or {}
        self.trials: List[Trial] = []
        self.notes: List[str] = []
        self.panel_of: Dict[str, str] = {}  # the side panel's title each step and rail entry shows
        self.application: Optional[Application] = None
        self.state: Optional[SweepState] = None
        self.dynamic: Dict[Tuple[str, int, int], Optional[List[bool]]] = {}
        self.volatile: List[str] = []
        self.moving = False  # whether tiles change by themselves (a live stream)
        self.shot_number = 0
        self.images = out / app

    # -- application -----------------------------------------------------------------------------------------------
    def start(self, state: SweepState) -> None:
        self.stop()
        self.application = Application(self.executable, self.profile.arguments, self.out / "settings" / self.app, self.visible, backend=self.backend,
                                       extra_environment=self.environment)
        for method, params in state.setup:
            result, error = self.application.try_call(method, params)
            # A command that computes in the background answers with its job: wait for it as the window does
            if not error and isinstance(result, dict) and isinstance(result.get("job"), str) and result.get("state", "running") == "running":
                result, error = self.application.try_call("app.job", {"job": result["job"], "wait_s": 900})
            if error:
                self.notes.append(f"{state.name}: {method} {json.dumps(params)} failed: {error}")
                self.log(f"  setup {method} failed: {error}")
            elif isinstance(result, dict) and result.get("jobs"):
                failed = [job for job in result["jobs"] if job.get("state") not in ("done", "succeeded", "finished")]
                if failed:
                    self.notes.append(f"{state.name}: {method} {json.dumps(params)}: job {failed}")
        self.state = state
        # Let the window settle (loading, first drawings) and measure what changes by itself
        time.sleep(2.0)
        self.baseline()

    def stop(self) -> None:
        if self.application is not None:
            self.application.stop()
            self.application = None

    def baseline(self) -> None:
        # What changes by itself (a live stream, a playing time): drawn four times over three seconds
        shots = [self.shoot("baseline-a")]
        states = [shown_state(self.inspect())]
        for _ in range(3):
            time.sleep(1.0)
            shots.append(self.shoot("baseline"))
            states.append(shown_state(self.inspect()))
        first = shots[0]
        # A layout change can preserve the pixel count but change which coordinates the mask covers.
        self.dynamic = {(tile, image.width, image.height): merge_masks(
            changed_mask(image, later[tile]) for later in shots[1:] if tile in later
        ) for tile, image in first.items()}
        self.volatile = sorted({path for later in states[1:] for path in state_changes(states[0], later)})
        moving = [tile for (tile, _, _), mask in self.dynamic.items() if mask is not None and sum(mask) >= MIN_CHANGED_PIXELS]
        self.moving = bool(moving)
        if moving:
            self.notes.append(f"{self.state.name if self.state else ''}: tiles change by themselves ({', '.join(moving)}); their changing pixels are left out")

    # -- observation -------------------------------------------------------------------------------------------------
    def inspect(self) -> Dict[str, Any]:
        assert self.application is not None
        return self.application.call("ui.inspect", {})

    def shown_tiles(self) -> List[str]:
        assert self.application is not None
        listed = self.application.call("ui.tiles.list", {})
        tiles = listed.get("tiles", []) if isinstance(listed, dict) else []
        return [tile["id"] for tile in tiles if tile.get("shown", True) and not tile.get("hidden", False) and not tile.get("undocked", False)]

    def shoot(self, name: str) -> Dict[str, Image]:
        assert self.application is not None
        images = {}
        folder = self.out / "settings" / self.app / "shots"
        folder.mkdir(parents=True, exist_ok=True)
        for tile in self.shown_tiles():
            self.shot_number += 1
            path = folder / f"{self.shot_number:05d}-{tile}.png"
            _, error = self.application.try_call("ui.screenshot", {"tile": tile, "file": str(path)})
            if not error and path.exists():
                images[tile] = read_png(path)
                path.unlink()
        return images

    def controls(self, surface: Optional[str] = None) -> List[Dict[str, Any]]:
        assert self.application is not None
        result, error = self.application.try_call("ui.controls.list", {"surface": surface} if surface else {})
        if error or not isinstance(result, dict):
            return []
        return result.get("surfaces", [])

    # -- trials ------------------------------------------------------------------------------------------------------
    def set_control(self, surface: str, control: Dict[str, Any], value: Any) -> str:
        assert self.application is not None
        if control.get("kind") == "command":
            result, error = self.application.try_call("ui.invoke", {"command": control["key"], "wait_s": 120})
            return error
        params: Dict[str, Any] = {"surface": surface, "control": control["key"]}
        if value is not None:
            params["value"] = value
        _, error = self.application.try_call("ui.controls.set", params)
        return error

    @staticmethod
    def matches(surface: str, prefixes: Optional[Sequence[str]]) -> bool:
        if prefixes is None:
            return True
        return any(surface == prefix or (prefix.endswith(":") and surface.startswith(prefix)) for prefix in prefixes)

    def sweep_surface(self, surface: Dict[str, Any], controls: Optional[Sequence[str]] = None) -> None:
        keys = [(control["key"], control.get("kind", "")) for control in surface.get("controls", [])]
        if controls is not None:
            keys = [(key, kind) for key, kind in keys if key.startswith(tuple(controls))]
        self.log(f"  {surface['id']} ({surface.get('title', '')}): {len(keys)} controls")
        form_has_action = any(kind == "action" for _, kind in keys)
        for key, _ in keys:
            self.sweep_control(surface["id"], key, form_has_action)

    def sweep_surfaces(self, prefixes: Optional[Sequence[str]], controls: Optional[Sequence[str]] = None) -> None:
        for surface in self.controls():
            # A hidden tile's controls are out of reach until it is shown again (View › Tiles)
            if surface.get("kind") != "navigation" and surface.get("shown", True) and self.matches(surface["id"], prefixes):
                self.sweep_surface(surface, controls)

    def navigation(self, surface: str) -> List[Dict[str, Any]]:
        listed = self.controls(surface)
        return listed[0].get("controls", []) if listed else []

    def go(self, state: SweepState, surface: str, entry: Dict[str, Any], prefixes: Sequence[str]) -> None:
        """Goes to a step or opens a rail entry as the person does, then sweeps what it shows."""
        assert self.application is not None
        moved = SweepState(f"{state.name} / {entry.get('label', entry['key'])}", state.setup + [("ui.controls.set", {"surface": surface, "control": entry["key"]})])
        if not entry.get("enabled", True):
            self.notes.append(f"{moved.name}: not reachable now")
            return
        # An entry at the rail's foot closes its panel when clicked again: it is shown already; so is a tab in front
        already = surface in ("rail", "dock") and entry.get("value")
        _, error = ("", "") if already else self.application.try_call("ui.controls.set", {"surface": surface, "control": entry["key"]})
        if error:
            self.notes.append(f"{moved.name}: {error}")
            return
        self.state = moved
        time.sleep(1.0)
        if surface in ("rail", "dock"):
            # The panel it shows in the dock
            panel = entry["key"].split(".")[-1]
            title = self.dock_title(panel)
            if title:
                self.panel_of[entry["key"]] = title
        else:
            listed = self.application.call("ui.tiles.list", {})
            side = listed.get("side_panel", {}) if isinstance(listed, dict) else {}
            if side.get("shown") and side.get("title"):
                self.panel_of[entry["key"]] = side["title"]
        self.baseline()
        self.log(f"{self.profile.title}: {moved.name}")
        self.sweep_surfaces(prefixes)
        self.sweep_wheel()
        self.sweep_scroll()
        self.sweep_tiles()

    def dock_title(self, panel: str) -> str:
        """@return The title of a panel shown in the dock (ui.dock.list); empty while it is not shown."""
        assert self.application is not None
        listed, error = self.application.try_call("ui.dock.list", {})
        if error or not isinstance(listed, dict):
            return ""
        for group in listed.get("groups", []):
            for shown in group.get("panels", []):
                if shown.get("id") == panel and shown.get("shown"):
                    return str(shown.get("title", ""))
        return ""

    def go_safely(self, state: SweepState, surface: str, entry: Dict[str, Any], prefixes: Sequence[str]) -> None:
        """go(), and when the window stops answering there (e.g. a native file dialog waits for a person), a note and
        the application started again in @p state."""
        try:
            self.go(state, surface, entry, prefixes)
        except SweepError as error:
            self.notes.append(f"{state.name} / {entry.get('label', entry['key'])}: the window stopped answering ({str(error)[:160]}); not swept")
            self.log(f"  {entry['key']}: the window stopped answering; started again")
            self.start(state)

    def sweep_state(self, state: SweepState) -> None:
        self.log(f"{self.profile.title}: {state.name}")
        self.start(state)
        self.sweep_surfaces(state.surfaces, state.controls)
        self.sweep_wheel()
        self.sweep_scroll()
        self.sweep_tiles()
        # Every workflow step with what it shows, then every side panel of the rail, as the person goes there
        for entry in self.navigation("steps"):
            if state.steps is None or entry["key"] in state.steps:
                self.go_safely(state, "steps", entry, state.step_surfaces)
        if state.rails is None or state.rails:
            if self.navigation("steps"):
                self.start(state)
            for entry in self.navigation("rail"):
                if state.rails is None or entry["key"] in state.rails:
                    self.go_safely(state, "rail", entry, ["panel:" + entry["key"][len("rail."):]])
            # Every tab of the dock: the step's panel, the inspector and the application's panels
            for entry in self.navigation("dock"):
                panel = entry["key"][len("dock.tab."):]
                if state.rails is None or entry["key"] in state.rails or "rail." + panel in state.rails:
                    self.go_safely(state, "dock", entry, [dock_surface(panel)])
        # Every tool of the palette, chosen as the person does, with its options in the context bar
        tools = [entry for entry in self.navigation("tools") if state.tools is None or entry["key"] in state.tools]
        if tools:
            self.start(state)
            for entry in tools:
                self.go_tool(state, entry)
        # The names, once every step and rail entry showed its panel
        self.state = state
        try:
            self.sweep_names()
        except SweepError as error:
            self.notes.append(f"{state.name}: the window stopped answering before its names were compared ({str(error)[:120]}); compared after a new start")
            self.start(state)
            self.sweep_names()
        self.sweep_menus()
        if self.commands:
            self.state = state
            self.start(state)
            self.sweep_commands(state)

    def go_tool(self, state: SweepState, entry: Dict[str, Any]) -> None:
        """Chooses a tool of the palette as the person does: it must become the active one, which the context bar shows
        with its options; then sweeps those options."""
        assert self.application is not None
        self.state = SweepState(f"{state.name} / tool {entry.get('label', entry['key'])}", state.setup + [("ui.controls.set", {"surface": "tools", "control": entry["key"]})])
        base = Trial(self.app, self.state.name, "tools", entry["key"], entry.get("label", ""), "tool")
        _, error = self.application.try_call("ui.controls.set", {"surface": "tools", "control": entry["key"]})
        if error:
            self.record(Trial(**{**asdict(base), "change": "choose", "outcome": "refused", "detail": error[:300]}))
            return
        listed = self.application.call("ui.tool.list", {})
        active = listed.get("active", "") if isinstance(listed, dict) else ""
        chosen = f"tool.{active}" == entry["key"]
        self.record(Trial(**{**asdict(base), "change": "choose", "outcome": "visible" if chosen else "no_effect",
                             "detail": "the context bar shows the tool" + (f"; it does not work in the focused view: {entry['reason']}" if entry.get("reason") else "")
                             if chosen else f"the active tool is still {active}"}))
        if chosen:
            self.baseline()
            self.sweep_surfaces(["context"])

    def current(self, surface: str, key: str) -> Optional[Dict[str, Any]]:
        for listed in self.controls(surface):
            for control in listed.get("controls", []):
                if control["key"] == key:
                    return dict(control, surface_shown=listed.get("shown", True))
        return None

    def record(self, trial: Trial) -> None:
        self.trials.append(trial)
        mark = "FLAG" if trial.flagged else "    "
        self.log(f"    {mark} {trial.outcome:24s} {trial.surface} {trial.key} [{trial.change}] {trial.detail[:100]}")

    def sweep_control(self, surface: str, key: str, form_has_action: bool) -> None:
        control = self.current(surface, key)
        if control is None:
            return
        base = Trial(self.app, self.state.name if self.state else "", surface, key, control.get("label", ""), control.get("kind", ""), control.get("group", ""))
        kind = control.get("kind")
        if kind in ("info", "custom"):
            return
        if kind in ("text", "path", "directory", "color"):
            self.record(Trial(**{**asdict(base), "outcome": "skipped", "detail": f"free input ({kind})"}))
            return
        if not control.get("visible", True):
            self.record(Trial(**{**asdict(base), "outcome": "hidden", "detail": "not shown now"}))
            return
        if not control.get("enabled", True):
            reason = control.get("reason", "")
            self.record(Trial(**{**asdict(base), "outcome": "disabled_with_reason" if reason else "disabled_without_reason", "reason": reason,
                                 "detail": reason or "disabled; the window says not why"}))
            return
        if key in self.profile.skip:
            self.record(Trial(**{**asdict(base), "outcome": "skipped", "detail": "acts beyond the application (a login item, other programs' settings)"}))
            return
        if kind in ("action", "menu", "quick_action") and unsafe(control):
            self.record(Trial(**{**asdict(base), "outcome": "skipped", "detail": "may open a file dialog, write, quit or record"}))
            return
        for description, value, back in changes_of(control):
            self.trial(base, surface, control, description, value, back, form_has_action)

    def trial(self, base: Trial, surface: str, control: Dict[str, Any], description: str, value: Any, back: Any, form_has_action: bool) -> None:
        assert self.application is not None
        before = self.shoot("before")
        # A button of the side panel may act on the panel itself (a list of channels, of events): it is compared too
        panel_box = self.side_box() if surface == "side" and control.get("kind") == "action" else None
        panel_before = self.window_crop(panel_box)
        inspected_before = self.inspect()
        state_before = shown_state(inspected_before)
        # A toast that replaces one of the same id says something new: its title tells
        toasts_before = list(inspected_before.get("toast_titles", inspected_before.get("toasts", [])))
        error = self.set_control(surface, control, value)
        if error:
            self.record(Trial(**{**asdict(base), "change": description, "outcome": "refused", "detail": error[:300]}))
            return
        time.sleep(0.4)
        # A toast may be gone by the time the tiles are drawn and compared: read it first
        inspected_early = self.inspect()
        after = self.shoot("after")
        changed = self.changed_tiles(before, after)
        if not changed:
            # Loading and drawing may take a moment
            time.sleep(1.6)
            after = self.shoot("after")
            changed = self.changed_tiles(before, after)
        panel_after = self.window_crop(panel_box)
        if panel_before is not None and panel_after is not None:
            moved = compare(panel_before, panel_after)
            # More than the pressed button's own focus ring
            if moved.visible and moved.box is not None and (moved.changed >= PANEL_CHANGE_PIXELS or moved.box[3] - moved.box[1] > PANEL_CHANGE_HEIGHT):
                changed["side panel"] = moved
        inspected_after = self.inspect()
        reported = state_changes(state_before, shown_state(inspected_after), self.volatile)
        toast = next((toast for inspected in (inspected_early, inspected_after) for toast in inspected.get("toast_titles", inspected.get("toasts", []))
                      if toast not in toasts_before), "")
        dialog = inspected_after.get("dialog") is not None or inspected_early.get("dialog") is not None
        now = self.current(surface, control["key"])
        value_changed = now is not None and now.get("value") != control.get("value")
        pixels = sum(difference.changed for difference in changed.values())
        outcome, detail = classify(control, surface, pixels, sorted(changed), reported, value_changed or value is not None, toast if isinstance(toast, str) else json.dumps(toast),
                                   dialog, form_has_action)
        if outcome in ("view_unchanged", "no_effect") and shown_as(control, value):
            outcome, detail = "same_as_shown", f"'{shown_as(control, value)}' already shows {value}"
        trial = Trial(**{**asdict(base), "change": description, "outcome": outcome, "detail": detail, "pixels": pixels, "tiles_changed": sorted(changed),
                         "state_changed": reported[:20], "toast": toast if isinstance(toast, str) else json.dumps(toast)})
        if trial.flagged:
            trial.images = self.keep_images(trial, before, after)
        self.record(trial)
        self.restore(surface, control, back, inspected_before, dialog, before)

    def side_box(self) -> Optional[Tuple[int, int, int, int]]:
        assert self.application is not None
        located, error = self.application.try_call("ui.wheel", {"target": "side", "notches": 0})
        if error or not isinstance(located, dict):
            return None
        x, y, w, h = (int(round(v)) for v in located.get("rect", [0, 0, 0, 0]))
        return (x, y, x + w, y + h) if w > 0 and h > 0 else None

    def window_crop(self, box: Optional[Tuple[int, int, int, int]]) -> Optional[Image]:
        if box is None:
            return None
        window = self.window_shot()
        return crop(window, box, 0) if window is not None else None

    def changed_tiles(self, before: Dict[str, Image], after: Dict[str, Image]) -> Dict[str, Difference]:
        out = {}
        for tile in sorted(set(before) | set(after)):
            if tile not in before or tile not in after:
                out[tile] = Difference(resized=True)
                continue
            image = after[tile]
            difference = compare(before[tile], image, self.dynamic.get((tile, image.width, image.height)))
            if difference.visible:
                out[tile] = difference
        return out

    def keep_images(self, trial: Trial, before: Dict[str, Image], after: Dict[str, Image]) -> Dict[str, str]:
        kept = {}
        slug = re.sub(r"[^A-Za-z0-9]+", "_", f"{trial.state}_{trial.surface}_{trial.key}_{trial.change}").strip("_")[:120]
        for tile in sorted(before):
            if tile not in after:
                continue
            for name, image in (("before", before[tile]), ("after", after[tile])):
                # Half size: the whole tile, as nothing changed in it
                small = downscale(image)
                path = self.images / f"{slug}-{tile}-{name}.png"
                write_png(path, small)
                kept[f"{tile}:{name}"] = str(path.relative_to(self.out))
        return kept

    def restore(self, surface: str, control: Dict[str, Any], back: Any, inspected_before: Dict[str, Any], dialog: bool,
                before: Optional[Dict[str, Image]] = None) -> None:
        assert self.application is not None
        if dialog:
            inspected = self.inspect()
            if isinstance(inspected.get("dialog"), dict) and inspected["dialog"].get("id"):
                self.application.try_call("ui.invoke", {"command": "dialog.cancel." + inspected["dialog"]["id"]})
        kind = control.get("kind")
        if back is not None or kind == "toggle":
            now = self.current(surface, control["key"])
            if now is not None and now.get("enabled", True):
                self.set_control(surface, control, back)
                # The window applies what it posted on its next frames
                time.sleep(0.4)
        if shown_state(self.inspect()) == shown_state(inspected_before) or not state_changes(shown_state(inspected_before), shown_state(self.inspect()), self.volatile):
            return
        # Set back and drawn as before: what differs in the report is what the change left computed (a field map)
        if back is not None and before is not None and not self.changed_tiles(before, self.shoot("restored")):
            return
        if kind in ("action", "menu", "quick_action", "command"):
            self.application.try_call("ui.invoke", {"command": "edit.undo"})
            if not state_changes(shown_state(inspected_before), shown_state(self.inspect()), self.volatile):
                return
        if self.moving:
            # A live stream changes what the window reports all the time: the control was set back, that is all one can check
            return
        self.notes.append(f"{self.state.name if self.state else ''}: {surface} {control['key']} could not be set back; the application was started again")
        self.log("    (started again)")
        assert self.state is not None
        self.start(self.state)

    def window_shot(self) -> Optional[Image]:
        assert self.application is not None
        self.shot_number += 1
        folder = self.out / "settings" / self.app / "shots"
        folder.mkdir(parents=True, exist_ok=True)
        path = folder / f"{self.shot_number:05d}-window.png"
        _, error = self.application.try_call("ui.screenshot", {"file": str(path)})
        if error or not path.exists():
            return None
        image = read_png(path)
        path.unlink()
        return image

    def wheel_targets(self) -> List[Tuple[str, str]]:
        targets = [(surface["id"], surface.get("title", "")) for surface in self.controls()
                   if surface.get("shown", True) and (surface["id"] == "side" or surface["id"].startswith("inspector:"))]
        return targets + [(f"tile:{tile}", tile) for tile in self.shown_tiles()]

    def sweep_wheel(self) -> None:
        """Turns the wheel one notch down over every inspector section, the side panel and every tile, and back up."""
        assert self.application is not None
        for target, title in self.wheel_targets():
            base = Trial(self.app, self.state.name if self.state else "", target, "wheel", f"Wheel over {title or target}", "wheel", change="one notch down")
            values_before = self.controls(target)
            before = self.window_shot()
            result, error = self.application.try_call("ui.wheel", {"target": target, "notches": -1})
            if error or not isinstance(result, dict):
                self.record(Trial(**{**asdict(base), "outcome": "skipped", "detail": f"not reachable: {error[:200]}"}))
                continue
            time.sleep(0.3)
            after = self.window_shot()
            values_after = self.controls(target)
            taken = result.get("taken_by", "none")
            x, y, w, h = (int(round(v)) for v in result.get("rect", [0, 0, 0, 0]))
            box = (x, y, x + w, y + h)
            moved = 0
            if before is not None and after is not None and w > 0 and h > 0:
                moved = compare(crop(before, box, 0), crop(after, box, 0)).changed
            stepped = taken == "target" and json.dumps(values_before, sort_keys=True) != json.dumps(values_after, sort_keys=True)
            outcome, detail = judge_wheel(target, taken, moved, stepped)
            trial = Trial(**{**asdict(base), "outcome": outcome, "detail": detail, "pixels": moved})
            if trial.flagged and before is not None and after is not None:
                slug = re.sub(r"[^A-Za-z0-9]+", "_", f"{trial.state}_{target}_wheel").strip("_")[:120]
                for name, image in (("before", before), ("after", after)):
                    path = self.images / f"{slug}-{name}.png"
                    write_png(path, crop(image, box, 8))
                    trial.images[name] = str(path.relative_to(self.out))
            self.record(trial)
            # Back up, so the next target is reached as before
            self.application.try_call("ui.wheel", {"target": target, "notches": 1})
            time.sleep(0.2)

    def scrolled(self, target: str, notches: int) -> Tuple[Optional[Image], Optional[Tuple[int, int, int, int]]]:
        """Turns the wheel over @p target until it stops moving (at most @p notches), then @return its drawing."""
        assert self.application is not None
        located, error = self.application.try_call("ui.wheel", {"target": target, "notches": 0})
        if error or not isinstance(located, dict):
            return None, None
        x, y, w, h = (int(round(v)) for v in located.get("rect", [0, 0, 0, 0]))
        box = (x, y, x + w, y + h)
        # At the panel's left margin, beside its controls, so the wheel scrolls and steps no number
        point = {"target": target} if target != "side" else {"x": x + 4.0, "y": y + h / 2.0}
        step = 5 if notches > 0 else -5
        for _ in range(0, abs(notches), 5):
            result, error = self.application.try_call("ui.wheel", {**point, "notches": step})
            if error or not isinstance(result, dict) or result.get("taken_by") == "none" or not result.get("handled", True):
                break
        window = self.window_shot()
        return (crop(window, box, 0) if window is not None and box is not None and box[2] > box[0] and box[3] > box[1] else None), box

    def sweep_scroll(self) -> None:
        """Scrolls the side panel and the inspector to their end and back: no gap before the first or after the last item."""
        assert self.application is not None
        for target, title in (("side", "the side panel"), ("inspector", "the inspector")):
            result, error = self.application.try_call("ui.wheel", {"target": target, "notches": 0})
            if error or not isinstance(result, dict):
                continue
            base = Trial(self.app, self.state.name if self.state else "", target, "scroll", f"Scrolling {title}", "scroll", change="to the end and back")
            start, _ = self.scrolled(target, 200)  # up: to its top first
            end, box = self.scrolled(target, -200)
            back, _ = self.scrolled(target, 200)
            if start is None or end is None or back is None:
                continue
            outcome, detail = judge_scroll(start, end, back)
            trial = Trial(**{**asdict(base), "outcome": outcome, "detail": detail})
            if trial.flagged:
                slug = re.sub(r"[^A-Za-z0-9]+", "_", f"{trial.state}_{target}_scroll").strip("_")[:120]
                for name, image in (("top", start), ("end", end), ("back", back)):
                    path = self.images / f"{slug}-{name}.png"
                    write_png(path, image)
                    trial.images[name] = str(path.relative_to(self.out))
            self.record(trial)

    def elements(self) -> List[Tuple[str, str, str]]:
        """@return Every named element of the window: (kind, name, what it shows or does)."""
        assert self.application is not None
        elements: List[Tuple[str, str, str]] = []
        listed = self.application.call("ui.tiles.list", {})
        for tile in listed.get("tiles", []) if isinstance(listed, dict) else []:
            elements.append(("tile", tile.get("title", ""), "tile:" + tile["id"]))
        if isinstance(listed, dict):
            # The side panel is the panel of the rail entry or step shown
            for title in sorted(set(self.panel_of.values()) | ({listed["side_panel"]["title"]} if listed.get("side_panel", {}).get("title") else set())):
                elements.append(("side panel", title, "panel:" + title))
        # A step and a rail entry that show the same side panel are one place
        # (Help › About opens the About panel of the rail)
        about = next((rail for rail, title in self.panel_of.items() if title.startswith("About ")), "rail.help")
        # A step and the rail entry of its name (e.g. rail.step, the panel of the step shown) are one place, also when
        # only one of them was visited
        navigation = {surface: self.navigation(surface) for surface in ("steps", "rail", "dock")}
        twins: Dict[str, str] = {}
        for step in navigation["steps"]:
            for rail in navigation["rail"]:
                if rail.get("label", "").lower() == step.get("label", "").lower():
                    twins[step["key"]], twins[rail["key"]] = rail["key"], step["key"]
        # The tab of the step's panel is named after the step: one place with the current step
        current = next((step["key"] for step in navigation["steps"] if step.get("value")), "")
        if current:
            twins["dock.tab.step"] = current

        def place(key: str) -> str:
            key = about if key == "app.about" else key
            known = [key, twins.get(key, key)]
            # A panel's tab, its entry in View › Panels and its rail entry are one place
            for prefix in ("dock.show.", "dock.tab.", "rail."):
                if key.startswith(prefix):
                    panel = key[len(prefix):]
                    known += ["dock.tab." + panel, "dock.show." + panel, "rail." + panel]
            for alias in known:
                if alias in self.panel_of:
                    return "panel:" + self.panel_of[alias]
            return target_of(twins[key] if key.startswith(("rail.", "dock.tab.")) and key in twins else key)

        # A rail entry that opens no panel brings its view: the tile of its name
        tiles = {tile.get("title", "").lower(): "tile:" + tile["id"] for tile in (listed.get("tiles", []) if isinstance(listed, dict) else [])}
        for surface in ("steps", "rail", "dock"):
            for entry in navigation[surface]:
                target = place(entry["key"])
                if surface == "rail" and entry["key"] not in self.panel_of and entry["key"] not in twins and entry.get("label", "").lower() in tiles:
                    target = tiles[entry.get("label", "").lower()]
                kind = {"steps": "step", "rail": "rail entry", "dock": "panel tab"}[surface]
                elements.append((kind, entry.get("label", ""), target))
        menus = self.application.call("ui.menus", {})
        for path, entry in menu_leaves(menus.get("menus", []) if isinstance(menus, dict) else []):
            elements.append((f"menu entry ({path})", entry.get("label", ""), place(entry["id"])))
        commands = self.application.call("ui.commands", {})
        for entry in commands.get("commands", []) if isinstance(commands, dict) else []:
            elements.append(("command", entry.get("label", ""), place(entry.get("id", ""))))
        return elements

    def sweep_names(self) -> None:
        """No two elements of the window carry the same name for different things."""
        base = Trial(self.app, self.state.name if self.state else "", "window", "names", "Names of the window's elements", "names", change="compared")
        duplicates = duplicate_names(self.elements())
        if not duplicates:
            self.record(Trial(**{**asdict(base), "outcome": "names_unique", "detail": "every name stands for one thing"}))
        for name, carriers in duplicates.items():
            self.record(Trial(**{**asdict(base), "key": f"names:{name}", "label": name, "outcome": "duplicate_name", "detail": "; ".join(carriers)[:400]}))

    def sweep_menus(self) -> None:
        """The menu bar has the standard menus, its entries are commands and no two show one shortcut."""
        assert self.application is not None
        base = Trial(self.app, self.state.name if self.state else "", "window", "menus", "Menu bar", "menus", change="compared")
        menus = self.application.call("ui.menus", {})
        commands = self.application.call("ui.commands", {})
        known = {entry.get("id", "") for entry in commands.get("commands", [])} if isinstance(commands, dict) else set()
        registry, _ = self.application.try_call("control.registry", {})
        if isinstance(registry, dict):
            known |= {entry.get("id", "") for entry in registry.get("commands", [])}
        found = judge_menus(menus.get("menus", []) if isinstance(menus, dict) else [], known)
        if not found:
            self.record(Trial(**{**asdict(base), "outcome": "menus_complete", "detail": "File, Edit, View, Window and Help; every entry a command, every shortcut once"}))
        for outcome, key, detail in found:
            self.record(Trial(**{**asdict(base), "key": key, "outcome": outcome, "detail": detail[:400]}))

    def sweep_tiles(self) -> None:
        """Hides each tile shown and brings it back with its entry of View › Tiles."""
        assert self.application is not None
        for tile in self.shown_tiles():
            base = Trial(self.app, self.state.name if self.state else "", f"tile:{tile}", f"arrange.tile.{tile}", f"Tile {tile}", "tile", change="hidden, then View › Tiles")
            _, error = self.application.try_call("ui.tiles.hide", {"tile": tile})
            if error:
                self.record(Trial(**{**asdict(base), "outcome": "skipped", "detail": f"cannot be hidden: {error[:200]}"}))
                continue
            menus = self.application.call("ui.menus", {})
            entry = next((item for path, item in menu_leaves(menus.get("menus", [])) if item.get("id") == f"arrange.tile.{tile}" and path.endswith("Tiles")), None)
            if entry is not None and entry.get("enabled", True) and not entry.get("checked", True):
                self.application.try_call("ui.invoke", {"command": entry["id"]})
            back = tile in self.shown_tiles()
            if not back:
                self.application.try_call("ui.tiles.show", {"tile": tile})
            detail = "View › Tiles brings it back" if back else ("View › Tiles has no unchecked entry for it" if entry is None or entry.get("checked", True)
                                                                 else "its entry of View › Tiles did not bring it back")
            self.record(Trial(**{**asdict(base), "outcome": "tile_comes_back" if back else "tile_lost", "detail": detail}))

    def sweep_commands(self, state: SweepState) -> None:
        assert self.application is not None
        listed = self.application.call("ui.commands", {})
        commands = [entry for entry in listed.get("commands", []) if entry.get("id")]
        self.log(f"  commands: {len(commands)}")
        for entry in commands:
            control = {"key": entry["id"], "label": entry.get("label", ""), "kind": "command", "enabled": entry.get("enabled", True)}
            base = Trial(self.app, state.name, "commands", entry["id"], entry.get("label", ""), "command", entry.get("group", ""))
            if not entry.get("enabled", True):
                self.record(Trial(**{**asdict(base), "outcome": "disabled_with_reason", "detail": "disabled in the palette"}))
                continue
            if unsafe(control) or entry["id"].startswith(("ui.", "rail.", "dialog.", "theme.", "view.palette", "app.", "control.", "help.")):
                self.record(Trial(**{**asdict(base), "outcome": "skipped", "detail": "opens a dialog, writes, quits, or changes the window itself"}))
                continue
            self.trial(base, "commands", control, "invoke", None, None, False)


def downscale(image: Image) -> Image:
    """@return The image at half size (every other pixel) when it is wider than 640 pixels."""
    if image.width <= 640:
        return image
    rows = []
    for y in range(0, image.height, 2):
        row = image.rgb[y * image.width * 3:(y + 1) * image.width * 3]
        rows.append(b"".join(row[x * 3:x * 3 + 3] for x in range(0, image.width, 2)))
    return Image((image.width + 1) // 2, (image.height + 1) // 2, b"".join(rows))


# ======================================================================================================================
# Reports
# ======================================================================================================================

def counts(trials: Sequence[Trial]) -> Dict[str, int]:
    out: Dict[str, int] = {}
    for trial in trials:
        out[trial.outcome] = out.get(trial.outcome, 0) + 1
    return dict(sorted(out.items()))


def markdown(app: str, title: str, trials: Sequence[Trial], notes: Sequence[str]) -> str:
    flagged = [trial for trial in trials if trial.flagged]
    lines = [f"# UI effect sweep: {title}", "", f"{len(trials)} changes of {len({(t.state, t.surface, t.key) for t in trials})} controls; "
             f"**{len(flagged)} flagged** ({len({(t.state, t.surface, t.key) for t in flagged})} controls).", "", "| Outcome | Changes |", "|---|---|"]
    lines += [f"| {'**' + outcome + '**' if outcome in FLAGGED else outcome} | {count} |" for outcome, count in counts(trials).items()]
    if notes:
        lines += ["", "## Notes", ""] + [f"- {note}" for note in notes]
    lines += ["", "## Flagged", ""]
    if not flagged:
        lines.append("None.")
    for trial in flagged:
        lines += [f"### {trial.label or trial.key} ({trial.state}, {trial.surface})", "",
                  f"- Control: `{trial.key}` ({trial.kind}{', ' + trial.group if trial.group else ''}), change {trial.change}",
                  f"- Outcome: **{trial.outcome}**: {trial.detail}"]
        if trial.state_changed:
            lines.append("- Reported: " + ", ".join(f"`{path}`" for path in trial.state_changed[:8]))
        for name, path in sorted(trial.images.items()):
            lines.append(f"- {name}: ![{name}]({path})")
        lines.append("")
    lines += ["## Every change", "", "| State | Surface | Control | Change | Outcome | Detail |", "|---|---|---|---|---|---|"]
    for trial in trials:
        detail = (trial.reason or trial.detail).replace("|", "\\|")[:160]
        lines.append(f"| {trial.state} | {trial.surface} | {trial.label or trial.key} | {trial.change} | {trial.outcome} | {detail} |")
    return "\n".join(lines) + "\n"


def write_reports(out: Path, app: str, title: str, trials: Sequence[Trial], notes: Sequence[str]) -> Dict[str, Any]:
    out.mkdir(parents=True, exist_ok=True)
    document = {"app": app, "title": title, "counts": counts(trials), "flagged": sum(1 for t in trials if t.flagged), "notes": list(notes),
                "trials": [asdict(trial) for trial in trials]}
    (out / f"{app}.json").write_text(json.dumps(document, indent=1) + "\n", encoding="utf-8")
    (out / f"{app}.md").write_text(markdown(app, title, trials, notes), encoding="utf-8")
    return document


def summary(documents: Sequence[Dict[str, Any]]) -> str:
    outcomes = sorted({outcome for document in documents for outcome in document["counts"]}, key=lambda o: (o not in FLAGGED, o))
    lines = ["# UI effect sweep", "", "| Application | Flagged | " + " | ".join(outcomes) + " |", "|---|---|" + "---|" * len(outcomes)]
    for document in documents:
        lines.append(f"| [{document['title']}]({document['app']}.md) | **{document['flagged']}** | " +
                     " | ".join(str(document["counts"].get(outcome, 0)) for outcome in outcomes) + " |")
    return "\n".join(lines) + "\n"


# ======================================================================================================================
# Command line
# ======================================================================================================================

def find_program(bin_dir: Path, program: str) -> Optional[Path]:
    for candidate in (bin_dir / program, bin_dir / f"{program}.exe", bin_dir / f"{program}.app" / "Contents" / "MacOS" / program):
        if candidate.is_file():
            return candidate
    return None


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0], formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bin", type=Path, default=REPO / "out" / "Release" / "bin", help="the folder of the applications")
    parser.add_argument("--out", type=Path, default=REPO / "build" / "ui-effect-sweep", help="where the reports go")
    parser.add_argument("--app", action="append", default=[], help="analyze, browse, scan, inspect, anonymize, digitize, launcher or all (repeatable)")
    parser.add_argument("--executable", action="append", default=[], metavar="PROGRAM=PATH",
                        help="where a program is, e.g. mne_analyze=build/.../mne_analyze (repeatable; else it is looked for in --bin)")
    parser.add_argument("--sample", type=Path, default=SAMPLE, help="the MNE sample data")
    parser.add_argument("--reduced", action="store_true", help="the short profile of each application (CI)")
    parser.add_argument("--commands", action="store_true", help="also run the palette's commands of the first state")
    parser.add_argument("--visible", action="store_true", help="show the windows instead of the offscreen platform")
    parser.add_argument("--backend", choices=("sdl", "qt"), default="sdl",
                        help="the window's toolkit: sdl (default; with SDL's dummy video driver it runs its frame loop and animations off screen) or qt")
    parser.add_argument("--strict", action="store_true", help="fail when a control is flagged")
    parser.add_argument("--state", action="append", default=[], help="only the states of these names")
    parser.add_argument("--summarize", action="store_true", help="only write summary.md of the <app>.json reports in --out")
    arguments = parser.parse_args(argv)

    if arguments.summarize:
        reports = [json.loads(path.read_text(encoding="utf-8")) for path in sorted(arguments.out.glob("*.json"))]
        reports = [report for report in reports if isinstance(report, dict) and "counts" in report]
        (arguments.out / "summary.md").write_text(summary(reports), encoding="utf-8")
        return 0

    # The applications work on the sweep's own copy of the sample data; the shared data must not change
    shared = arguments.sample
    if not shared.exists():
        print(f"no sample data at {shared}", file=sys.stderr)
        return 2
    copy = data_copy(shared, arguments.out / "data" / "MNE-sample-data")
    # A home of their own: what an application writes for the person (login items, settings of other programs, caches)
    # stays in the sweep's folder
    home = arguments.out / "home"
    home.mkdir(parents=True, exist_ok=True)
    environment = {"MNE_DATASETS_SAMPLE_PATH": str(copy.parent), "MNE_DATA": str(copy.parent), "HOME": str(home)}
    before = snapshot(shared)
    known = profiles(copy)
    apps = list(known) if not arguments.app or "all" in arguments.app else arguments.app
    unknown = [app for app in apps if app not in known]
    if unknown:
        parser.error(f"unknown application(s): {', '.join(unknown)}")
    documents = []
    flagged = 0
    for app in apps:
        profile = known[app]
        given = dict(item.split("=", 1) for item in arguments.executable if "=" in item)
        executable = Path(given[profile.program]) if profile.program in given else find_program(arguments.bin, profile.program)
        if executable is None:
            print(f"{profile.program} not found in {arguments.bin}", file=sys.stderr)
            return 2
        missing = [str(path) for path in profile.requires if not path.exists()]
        if missing:
            print(f"{profile.title}: missing {', '.join(missing)}", file=sys.stderr)
            return 2
        sweep = Sweep(app, profile, executable, arguments.out, arguments.visible, arguments.commands, arguments.reduced, backend=arguments.backend,
                      environment=environment)
        states = profile.reduced if arguments.reduced else profile.states
        if arguments.state:
            states = [state for state in states if state.name in arguments.state]
        try:
            for state in states:
                sweep.sweep_state(state)
        except SweepError as error:
            sweep.notes.append(f"the sweep stopped: {error}")
            print(f"{profile.title}: {error}", file=sys.stderr)
            traceback.print_exc()
            sweep.stop()
            document = write_reports(arguments.out, app, profile.title, sweep.trials, sweep.notes)
            documents.append(document)
            (arguments.out / "summary.md").write_text(summary(documents), encoding="utf-8")
            return 2
        finally:
            sweep.stop()
        changed = data_changes(before, snapshot(shared))
        if changed:
            sweep.notes.append("THE SHARED DATA CHANGED: " + "; ".join(changed[:20]))
        document = write_reports(arguments.out, app, profile.title, sweep.trials, sweep.notes)
        documents.append(document)
        flagged += document["flagged"]
        if changed:
            print(f"ERROR: {profile.title} wrote into the shared data {shared}:\n  " + "\n  ".join(changed), file=sys.stderr)
            (arguments.out / "summary.md").write_text(summary(documents), encoding="utf-8")
            return 3
        print(f"{profile.title}: {document['flagged']} flagged, {document['counts']}")
    (arguments.out / "summary.md").write_text(summary(documents), encoding="utf-8")
    return 1 if arguments.strict and flagged else 0


if __name__ == "__main__":
    sys.exit(main())
