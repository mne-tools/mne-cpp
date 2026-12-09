#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Check where the gallery figures place their data against the expected anatomy (T19.4) and count placement warnings (T19.6).
"""Check where the gallery figures place their data against the expected anatomy (T19.4, T19.6).

An example that places data in space writes, next to each such figure ``NN_<name>.png``, a placement record
``NN_<name>.placement.json`` (``mne::viz::FigurePlacement``): the points the figure shows, each with its role
(``peak``, ``dipole``, ``sensor``, ...), and where it is - a vertex of a hemisphere of the subject's FreeSurfer
surfaces, a position in metres in the record's coordinate frame (``mri``, ``head``, ``device``), a channel name, a
position on a 2-D layout - with an optional value and time. The record states what the figure shows, not what the
anatomy is: the anatomy is looked up here, independently of the C++ code, from the FreeSurfer surfaces and
annotations, the BEM surfaces, the head <-> MRI transform and the channel positions of the measurement file.

``src/examples/<example>/expected_anatomy.json`` declares, per figure name (the file name without ``NN_`` and
extension), what must hold for the record:

.. code-block:: json

    {
      "anatomy": {"subjects_dir": "resources/data/MNE-sample-data/subjects", "subject": "sample",
                  "trans": "resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw-trans.fif",
                  "info": "resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif"},
      "figures": {
        "source_estimate": {"why": "...", "expect": [
          {"points": "peak", "hemi": "lh", "label": {"atlas": "aparc", "in": ["superiortemporal", "transversetemporal"]},
           "time_ms": [60, 160]}]}},
      "no_expectation": {"peak_time_course": "a time course, it places nothing in space"},
      "warnings": {"empty-cluster": "why this example expects it"}
    }

An expectation selects points by ``points`` (role), optionally ``hemi``, ``name``, ``at_ms`` ([lo, hi] of the point's
time) and ``select`` (``all``, ``largest`` or ``smallest`` by value), checks ``count`` ([min, max] selected points) and
requires every predicate for at least ``min_fraction`` (default 1) of them:

``label``         ``{"atlas", "in": [...], "surface"}``: the annotation label of the point's vertex, or for a point
                  without vertex the label of the nearest vertex of ``surface`` (default ``pial``), is one of ``in``.
``label_is_name`` atlas: the label of the point's vertex is the point's name (a parcel drawn on its own vertices).
``time_ms``       [lo, hi]: the point's time, or the record's time.
``value``         [lo, hi]: the value the figure shows at the point.
``channel_in``    channels: the point is at one of them (an extremum of a field where MNE-Python has it).
``inside`` / ``outside``  a closed surface (``bem/inner_skull.surf``) the point lies inside / outside of.
``distance_mm``   ``{"to", "range"}``: distance to a surface (``bem/outer_skin.surf``, ``white``
                  for both hemispheres' white surfaces), to the nearest point of a role (``points:true_source``, in the
                  record's frame), to the nearest digitizer point of the measurement (``dig:hpi``, ``dig:extra``,
                  ``dig:all``) or to a position (``{"mri_mm": [x, y, z]}``, e.g. MNE-Python's peak); with
                  ``"to_vertex": true`` to the nearest vertex of the surface, as mne measures ``mindist``.
``head_mm``       ``{"x": [lo, hi], "abs_x": [lo, hi], "y": ..., "z": ...}``: the position in head coordinates.
``same_side_as``  role: the point lies in the same hemisphere of the head (sign of x in head coordinates) as the
                  first point of that role.
``layout_matches_channel``  the point's 2-D layout position is on the side and at the front/back where its channel is
                  (sign of x and y as measured - MEG sensors in device, electrodes in head coordinates - for channels
                  more than 3 cm off the midline / the ear plane).
``layout_matches_1020_name``  the point's 2-D layout position is where its 10-20 name says: odd numbers left, even
                  right, ``z`` on the midline, Fp/AF/F in front, P/PO/O/I at the back.
``voxel_matches`` volume: the point's voxel of the volume (``mri/T1.mgz``) is at its position (surface RAS).

Independently of the expectations, a point with a vertex and a position must lie on that vertex of the record's
``surface`` (default ``white``) in the record's frame: label ids passed as vertices, or a position in the wrong frame,
fail here. A figure whose record has no expectation fails, as does an expectation without record; a figure listed under
``no_expectation`` (with its reason) may still write a record, whose vertices and positions are then checked. An example
whose ``main.cpp`` uses a spatial API (``SPATIAL_API``) must have the file, and the file must name every figure the
example writes.

Placement warnings carry a stable code, ``[placement/<code>]`` (``mne::placement_issue_tag``); an example run fails
on every code it does not list under ``warnings`` with a reason, and on a listed code it no longer emits.
"""

from __future__ import annotations

import functools
import json
import math
import re
import struct
from pathlib import Path

RECORD_SUFFIX = ".placement.json"
EXPECTATIONS = "expected_anatomy.json"
WARNING_TAG = re.compile(r"\[placement/([a-z0-9-]+)\]")
# Every code the library emits (mne::PlacementIssue); a tag with another code is an error of its own.
WARNING_CODES = ("source-off-mesh", "vertex-not-in-source-space", "empty-cluster", "missing-transform", "frame-mismatch")
# Sources of examples that place data in space; such an example declares its expectations.
SPATIAL_API = re.compile(r"\b(BrainSnapshot|TopoMapFigure|map_source_values|spread_over_surface|SensorLayoutFigure|"
                         r"LayoutMaker|SensorFieldMapper|MRISlicer|FigurePlacement)\b")
FRAMES = {"device": 1, "head": 4, "mri": 5}
POSITION_TOLERANCE_MM = 1.0
SIDE_MARGIN_M = 0.03


class PlacementError(Exception):
    """An expectation file, record or anatomy file that cannot be used."""


# ---------------------------------------------------------------------------------------------------------------------
# Readers: FreeSurfer surfaces and annotations, FIFF transforms, channels and digitizer points, in pure Python
# ---------------------------------------------------------------------------------------------------------------------

def read_surface(path: Path) -> tuple[list[tuple[float, float, float]], list[tuple[int, int, int]]]:
    """Vertices in metres and triangles of a FreeSurfer triangle file (``lh.white``, ``bem/inner_skull.surf``)."""
    data = path.read_bytes()
    if data[:3] != b"\xff\xff\xfe":
        raise PlacementError(f"{path}: not a FreeSurfer triangle file")
    pos = data.index(b"\n", 3) + 1  # "created by ..." line
    if data[pos:pos + 1] == b"\n":
        pos += 1
    nvert, nface = struct.unpack_from(">ii", data, pos)
    pos += 8
    coords = struct.unpack_from(f">{3 * nvert}f", data, pos)
    pos += 12 * nvert
    faces = struct.unpack_from(f">{3 * nface}i", data, pos)
    vertices = [(coords[3 * i] / 1000.0, coords[3 * i + 1] / 1000.0, coords[3 * i + 2] / 1000.0) for i in range(nvert)]
    return vertices, [(faces[3 * i], faces[3 * i + 1], faces[3 * i + 2]) for i in range(nface)]


def read_annotation(path: Path) -> list[str]:
    """Label name per vertex of a FreeSurfer annotation (``lh.aparc.annot``); ``unknown`` where no label is."""
    data = path.read_bytes()
    (nvert,) = struct.unpack_from(">i", data, 0)
    pairs = struct.unpack_from(f">{2 * nvert}i", data, 4)
    pos = 4 + 8 * nvert
    names: dict[int, str] = {}

    def read_int() -> int:
        nonlocal pos
        (value,) = struct.unpack_from(">i", data, pos)
        pos += 4
        return value

    def read_string() -> str:
        nonlocal pos
        length = read_int()
        text = data[pos:pos + length].split(b"\x00", 1)[0].decode("latin-1")
        pos += length
        return text

    if pos < len(data) and read_int() == 1:
        entries = read_int()
        if entries > 0:  # old format: the entries follow the file name, their index is their position
            read_string()
            for _ in range(entries):
                name = read_string()
                r, g, b, _a = (read_int() for _ in range(4))
                names[r + (g << 8) + (b << 16)] = name
        else:
            if -entries != 2:
                raise PlacementError(f"{path}: annotation colour table version {-entries} is not supported")
            read_int()  # largest structure index
            read_string()
            for _ in range(read_int()):
                read_int()
                name = read_string()
                r, g, b, _a = (read_int() for _ in range(4))
                names[r + (g << 8) + (b << 16)] = name
    labels = ["unknown"] * nvert
    for i in range(nvert):
        vertex, value = pairs[2 * i], pairs[2 * i + 1]
        if 0 <= vertex < nvert:
            labels[vertex] = names.get(value, "unknown")
    return labels


def read_fiff(path: Path) -> dict:
    """The coordinate transforms, channels (name -> (kind, position)) and digitizer points of a FIFF file.

    Reads the tag headers one after the other and only the data of the three kinds of tags, so a large raw file is
    read quickly.
    """
    transforms: list[tuple[int, int, list[list[float]]]] = []
    channels: dict[str, tuple[int, tuple[float, float, float]]] = {}
    digitizer: list[tuple[int, int, tuple[float, float, float]]] = []
    with path.open("rb") as stream:
        stream.seek(0, 2)
        size = stream.tell()
        pos = 0
        while pos + 16 <= size:
            stream.seek(pos)
            kind, _type, length, following = struct.unpack(">iiii", stream.read(16))
            if length < 0:
                break
            if kind == 222 and length >= 80:  # FIFF_COORD_TRANS
                values = struct.unpack(">ii12f", stream.read(56))
                rot, move = values[2:11], values[11:14]
                matrix = [[rot[0], rot[1], rot[2], move[0]], [rot[3], rot[4], rot[5], move[1]],
                          [rot[6], rot[7], rot[8], move[2]], [0.0, 0.0, 0.0, 1.0]]
                transforms.append((values[0], values[1], matrix))
            elif kind == 203 and length >= 96:  # FIFF_CH_INFO
                values = struct.unpack(">iiiffi12fii16s", stream.read(96))
                name = values[20].split(b"\x00", 1)[0].decode("latin-1")
                channels[name] = (values[2], (values[6], values[7], values[8]))
            elif kind == 213 and length >= 20:  # FIFF_DIG_POINT
                values = struct.unpack(">ii3f", stream.read(20))
                digitizer.append((values[0], values[1], (values[2], values[3], values[4])))
            pos = following if following > 0 else pos + 16 + length
            if following < 0:
                break
    return {"transforms": transforms, "channels": channels, "digitizer": digitizer}


def read_mgh_tkr(path: Path) -> list[list[float]]:
    """The voxel to surface RAS (tkr) transform, in mm, of an MGH or MGZ volume (``mri/T1.mgz``)."""
    import gzip
    opener = gzip.open if path.suffix == ".mgz" else open
    with opener(path, "rb") as stream:
        header = stream.read(90)
    _version, width, height, depth, _frames, _type, _dof, good = struct.unpack_from(">7ih", header, 0)
    if not good:
        raise PlacementError(f"{path}: no voxel to RAS transform in the header")
    spacing = struct.unpack_from(">3f", header, 30)
    mdc = struct.unpack_from(">9f", header, 42)  # x_r, x_a, x_s, y_r, ... : the columns of the direction cosines
    linear = [[mdc[3 * c + r] * spacing[c] for c in range(3)] for r in range(3)]
    center = (width / 2.0, height / 2.0, depth / 2.0)
    move = [-sum(linear[r][c] * center[c] for c in range(3)) for r in range(3)]
    return [linear[0] + [move[0]], linear[1] + [move[1]], linear[2] + [move[2]], [0.0, 0.0, 0.0, 1.0]]


# ---------------------------------------------------------------------------------------------------------------------
# Geometry
# ---------------------------------------------------------------------------------------------------------------------

def apply(matrix: list[list[float]], point) -> tuple[float, float, float]:
    """A 4 x 4 transform applied to a point."""
    x, y, z = point
    return tuple(matrix[r][0] * x + matrix[r][1] * y + matrix[r][2] * z + matrix[r][3] for r in range(3))


def invert(matrix: list[list[float]]) -> list[list[float]]:
    """Inverse of a rigid 4 x 4 transform."""
    rot = [[matrix[c][r] for c in range(3)] for r in range(3)]
    move = [-sum(rot[r][c] * matrix[c][3] for c in range(3)) for r in range(3)]
    return [rot[0] + [move[0]], rot[1] + [move[1]], rot[2] + [move[2]], [0.0, 0.0, 0.0, 1.0]]


def distance(a, b) -> float:
    return math.sqrt((a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2 + (a[2] - b[2]) ** 2)


def nearest(vertices, point) -> tuple[int, float]:
    """Index of and distance to the vertex nearest to a point."""
    px, py, pz = point
    best, best_d2 = -1, math.inf
    for i, (x, y, z) in enumerate(vertices):
        d2 = (x - px) ** 2 + (y - py) ** 2 + (z - pz) ** 2
        if d2 < best_d2:
            best, best_d2 = i, d2
    return best, math.sqrt(best_d2)


def triangle_distance(point, a, b, c) -> float:
    """Distance from a point to a triangle (Ericson, Real-Time Collision Detection, 5.1.5)."""
    def sub(u, v):
        return (u[0] - v[0], u[1] - v[1], u[2] - v[2])

    def dot(u, v):
        return u[0] * v[0] + u[1] * v[1] + u[2] * v[2]

    ab, ac, ap = sub(b, a), sub(c, a), sub(point, a)
    d1, d2 = dot(ab, ap), dot(ac, ap)
    if d1 <= 0.0 and d2 <= 0.0:
        return distance(point, a)
    bp = sub(point, b)
    d3, d4 = dot(ab, bp), dot(ac, bp)
    if d3 >= 0.0 and d4 <= d3:
        return distance(point, b)
    vc = d1 * d4 - d3 * d2
    if vc <= 0.0 and d1 >= 0.0 and d3 <= 0.0:
        t = d1 / (d1 - d3)
        return distance(point, (a[0] + t * ab[0], a[1] + t * ab[1], a[2] + t * ab[2]))
    cp = sub(point, c)
    d5, d6 = dot(ab, cp), dot(ac, cp)
    if d6 >= 0.0 and d5 <= d6:
        return distance(point, c)
    vb = d5 * d2 - d1 * d6
    if vb <= 0.0 and d2 >= 0.0 and d6 <= 0.0:
        t = d2 / (d2 - d6)
        return distance(point, (a[0] + t * ac[0], a[1] + t * ac[1], a[2] + t * ac[2]))
    va = d3 * d6 - d5 * d4
    if va <= 0.0 and d4 - d3 >= 0.0 and d5 - d6 >= 0.0:
        t = (d4 - d3) / ((d4 - d3) + (d5 - d6))
        return distance(point, (b[0] + t * (c[0] - b[0]), b[1] + t * (c[1] - b[1]), b[2] + t * (c[2] - b[2])))
    denominator = 1.0 / (va + vb + vc)
    v, w = vb * denominator, vc * denominator
    return distance(point, (a[0] + ab[0] * v + ac[0] * w, a[1] + ab[1] * v + ac[1] * w, a[2] + ab[2] * v + ac[2] * w))


def surface_distance(vertices, faces, point) -> float:
    """Distance from a point to a surface: to the triangles around its nearest vertex, or to that vertex without triangles."""
    index, gap = nearest(vertices, point)
    around = [f for f in faces if index in f]
    return min((triangle_distance(point, vertices[a], vertices[b], vertices[c]) for a, b, c in around), default=gap)


def inside(vertices, faces, point) -> bool:
    """Whether a point lies inside a closed triangle mesh: the parity of the crossings of a ray from it."""
    direction = (0.5773502691896258, 0.5773502691896257, 0.5773502691896259)
    crossings = 0
    for a, b, c in faces:
        v0, v1, v2 = vertices[a], vertices[b], vertices[c]
        e1 = (v1[0] - v0[0], v1[1] - v0[1], v1[2] - v0[2])
        e2 = (v2[0] - v0[0], v2[1] - v0[1], v2[2] - v0[2])
        p = (direction[1] * e2[2] - direction[2] * e2[1], direction[2] * e2[0] - direction[0] * e2[2],
             direction[0] * e2[1] - direction[1] * e2[0])
        det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2]
        if abs(det) < 1e-18:
            continue
        t = (point[0] - v0[0], point[1] - v0[1], point[2] - v0[2])
        u = (t[0] * p[0] + t[1] * p[1] + t[2] * p[2]) / det
        if u < 0.0 or u > 1.0:
            continue
        q = (t[1] * e1[2] - t[2] * e1[1], t[2] * e1[0] - t[0] * e1[2], t[0] * e1[1] - t[1] * e1[0])
        v = (direction[0] * q[0] + direction[1] * q[1] + direction[2] * q[2]) / det
        if v < 0.0 or u + v > 1.0:
            continue
        if (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) / det > 0.0:
            crossings += 1
    return crossings % 2 == 1


# ---------------------------------------------------------------------------------------------------------------------
# The anatomy of a figure
# ---------------------------------------------------------------------------------------------------------------------

class Anatomy:
    """The subject's surfaces and annotations, the head <-> MRI transform and the channels an expectation refers to."""

    def __init__(self, root: Path, spec: dict):
        self.root = root
        self.spec = spec

    def _path(self, key: str) -> Path:
        if key not in self.spec:
            raise PlacementError(f"the expectation needs anatomy.{key}")
        return self.root / self.spec[key]

    @functools.cached_property
    def subject_dir(self) -> Path:
        return self._path("subjects_dir") / self.spec.get("subject", "sample")

    @functools.lru_cache(maxsize=None)
    def surface(self, name: str):
        """A surface by its path below the subject (``bem/inner_skull.surf``, ``surf/lh.white``)."""
        path = self.subject_dir / name
        if not path.is_file():
            raise PlacementError(f"no surface {path}")
        return read_surface(path)

    def hemisphere_surface(self, hemi: str, kind: str):
        return self.surface(f"surf/{hemi}.{kind}")

    @functools.lru_cache(maxsize=None)
    def labels(self, hemi: str, atlas: str) -> list[str]:
        path = self.subject_dir / "label" / f"{hemi}.{atlas}.annot"
        if not path.is_file():
            raise PlacementError(f"no annotation {path}")
        return read_annotation(path)

    @functools.cached_property
    def _trans(self) -> dict:
        return read_fiff(self._path("trans"))

    @functools.cached_property
    def _info(self) -> dict:
        return read_fiff(self._path("info"))

    def to_mri(self, frame: str) -> list[list[float]]:
        """The transform from a frame (``mri``, ``head``, ``device``) into MRI coordinates."""
        if frame not in FRAMES:
            raise PlacementError(f"unknown coordinate frame '{frame}'")
        identity = [[1.0, 0.0, 0.0, 0.0], [0.0, 1.0, 0.0, 0.0], [0.0, 0.0, 1.0, 0.0], [0.0, 0.0, 0.0, 1.0]]
        if frame == "mri":
            return identity
        head_to_mri = None
        for source, target, matrix in self._trans["transforms"]:
            if (source, target) == (4, 5):
                head_to_mri = matrix
            elif (source, target) == (5, 4):
                head_to_mri = invert(matrix)
        if head_to_mri is None:
            raise PlacementError(f"{self._path('trans')} holds no head <-> MRI transform")
        if frame == "head":
            return head_to_mri
        device_to_head = self.device_to_head()
        return [[sum(head_to_mri[r][k] * device_to_head[k][c] for k in range(4)) for c in range(4)] for r in range(4)]

    def device_to_head(self) -> list[list[float]]:
        for source, target, matrix in self._info["transforms"]:
            if (source, target) == (1, 4):
                return matrix
        raise PlacementError(f"{self._path('info')} holds no device -> head transform")

    def channel_native(self, name: str) -> tuple[float, float, float]:
        """Position of a channel as measured: MEG sensors in device, electrodes in head coordinates."""
        if name not in self._info["channels"]:
            raise PlacementError(f"no channel '{name}' in {self._path('info')}")
        return self._info["channels"][name][1]

    def channel_head(self, name: str) -> tuple[float, float, float]:
        """Position of a channel in head coordinates: MEG sensors moved with dev_head_t, electrodes as stored."""
        if name not in self._info["channels"]:
            raise PlacementError(f"no channel '{name}' in {self._path('info')}")
        kind, position = self._info["channels"][name]
        return apply(self.device_to_head(), position) if kind == 1 else position

    @functools.lru_cache(maxsize=None)
    def voxel_to_ras(self, volume: str) -> list[list[float]]:
        """Voxel to surface RAS transform in mm of a volume below the subject (``mri/T1.mgz``)."""
        path = self.subject_dir / volume
        if not path.is_file():
            raise PlacementError(f"no volume {path}")
        return read_mgh_tkr(path)

    def digitizer(self, kind: str) -> list[tuple[float, float, float]]:
        """Digitizer points of the measurement in head coordinates: ``cardinal``, ``hpi``, ``eeg``, ``extra`` or ``all``."""
        kinds = {"cardinal": 1, "hpi": 2, "eeg": 3, "extra": 4}
        if kind != "all" and kind not in kinds:
            raise PlacementError(f"unknown digitizer kind '{kind}'")
        return [r for k, _ident, r in self._info["digitizer"] if kind == "all" or k == kinds[kind]]


# ---------------------------------------------------------------------------------------------------------------------
# Checks
# ---------------------------------------------------------------------------------------------------------------------

def figure_name(path: Path) -> str:
    """``source_estimate`` of ``01_source_estimate.png`` or ``01_source_estimate.placement.json``."""
    stem = path.name[:-len(RECORD_SUFFIX)] if path.name.endswith(RECORD_SUFFIX) else path.stem
    return re.sub(r"^\d+_", "", stem)


class Point:
    """A point of a record, with its position in MRI coordinates once resolved."""

    def __init__(self, data: dict, record: dict, anatomy: Anatomy):
        self.data = data
        self.record = record
        self.anatomy = anatomy
        self.role = data.get("role", "")
        self.hemi = data.get("hemi")
        self.vertex = data.get("vertex")
        self.name = data.get("name", "")
        self.value = data.get("value")
        self.time_ms = data.get("time_ms", record.get("time_ms"))

    def describe(self) -> str:
        parts = [self.role]
        if self.name:
            parts.append(f"'{self.name}'")
        if "channel" in self.data:
            parts.append(self.data["channel"])
        if self.hemi is not None and self.vertex is not None:
            parts.append(f"{self.hemi} vertex {self.vertex}")
        return " ".join(parts)

    @functools.cached_property
    def frame(self) -> str:
        return self.data.get("frame", self.record.get("frame", "mri"))

    def in_frame(self, frame: str) -> tuple[float, float, float] | None:
        """Position in a coordinate frame: given, or of the channel, or of the vertex on the record's surface.

        Positions in the record's own frame are compared without a transform, so a synthetic example needs no
        anatomy for distances between its points.
        """
        if "position" in self.data:
            position = tuple(self.data["position"])
            if self.frame == frame:
                return position
            return apply(invert(self.anatomy.to_mri(frame)), apply(self.anatomy.to_mri(self.frame), position))
        if "channel" in self.data:
            head = self.anatomy.channel_head(self.data["channel"])
            return head if frame == "head" else apply(invert(self.anatomy.to_mri(frame)), apply(self.anatomy.to_mri("head"), head))
        if self.hemi in ("lh", "rh") and isinstance(self.vertex, int):
            vertices, _ = self.anatomy.hemisphere_surface(self.hemi, self.record.get("surface", "white"))
            if 0 <= self.vertex < len(vertices):
                return vertices[self.vertex] if frame == "mri" else apply(invert(self.anatomy.to_mri(frame)), vertices[self.vertex])
        return None

    @functools.cached_property
    def mri(self) -> tuple[float, float, float] | None:
        return self.in_frame("mri")

    @functools.cached_property
    def head(self) -> tuple[float, float, float] | None:
        return self.in_frame("head")

    def label(self, atlas: str, surface: str = "pial") -> str | None:
        if self.hemi in ("lh", "rh") and isinstance(self.vertex, int):
            labels = self.anatomy.labels(self.hemi, atlas)
            return labels[self.vertex] if 0 <= self.vertex < len(labels) else None
        if self.mri is None:
            return None
        best = None
        for hemi in ("lh", "rh"):
            index, dist = nearest(self.anatomy.hemisphere_surface(hemi, surface)[0], self.mri)
            if best is None or dist < best[0]:
                best = (dist, hemi, index)
        return f"{best[1]} {self.anatomy.labels(best[1], atlas)[best[2]]}"


def vertex_problems(point: Point) -> list[str]:
    """A point with a vertex must name a vertex of its hemisphere, and its position must be that vertex's."""
    if point.vertex is None:
        return []
    if point.hemi not in ("lh", "rh") or not isinstance(point.vertex, int):
        return [f"{point.describe()}: a vertex needs hemi 'lh' or 'rh'"]
    surface = point.record.get("surface", "white")
    vertices, _ = point.anatomy.hemisphere_surface(point.hemi, surface)
    if not 0 <= point.vertex < len(vertices):
        return [f"{point.describe()}: no such vertex on {point.hemi}.{surface} ({len(vertices)} vertices)"]
    if "position" in point.data:
        gap = 1000.0 * distance(point.mri, vertices[point.vertex])
        if gap > POSITION_TOLERANCE_MM:
            return [f"{point.describe()}: its position is {gap:.1f} mm from that vertex of {point.hemi}.{surface} "
                    f"(wrong vertex or wrong coordinate frame)"]
    return []


TEN_TWENTY = re.compile(r"^(Fp|AF|FC|FT|F|CP|TP|C|T|PO|P|O|I|A|M)(\d+|z)$", re.IGNORECASE)
FRONT_PREFIXES = ("fp", "af", "f")
BACK_PREFIXES = ("po", "p", "o", "i")


def ten_twenty_side(name: str) -> tuple[int | None, int | None]:
    """Expected sign of x (left -1, right 1, midline 0) and of y (back -1, front 1) of a 10-20 electrode name."""
    match = TEN_TWENTY.match(name)
    if not match:
        return None, None
    prefix, number = match.group(1).lower(), match.group(2).lower()
    x = 0 if number == "z" else (-1 if int(number) % 2 == 1 else 1)
    y = 1 if prefix in FRONT_PREFIXES else -1 if prefix in BACK_PREFIXES else None
    return x, y


def in_range(value: float, bounds) -> bool:
    return bounds[0] <= value <= bounds[1]


def predicate_problems(point: Point, expectation: dict, points: list[Point]) -> list[str]:
    """What the point violates of the predicates of one expectation."""
    problems = []
    where = point.describe()
    if "label" in expectation:
        spec = expectation["label"]
        found = point.label(spec.get("atlas", "aparc"), spec.get("surface", "pial"))
        name = found.split(" ", 1)[-1] if found else None
        if name not in spec["in"]:
            problems.append(f"{where}: {spec.get('atlas', 'aparc')} label {found}, expected one of {', '.join(spec['in'])}")
    if "label_is_name" in expectation:
        found = point.label(expectation["label_is_name"])
        if found != point.name:
            problems.append(f"{where}: drawn as '{point.name}' on a vertex of {found}")
    if "value" in expectation and (point.value is None or not in_range(point.value, expectation["value"])):
        problems.append(f"{where}: value {point.value}, expected {expectation['value'][0]} to {expectation['value'][1]}")
    if "channel_in" in expectation and point.data.get("channel") not in expectation["channel_in"]:
        problems.append(f"{where}: at channel {point.data.get('channel')}, expected one of {', '.join(expectation['channel_in'])}")
    if "time_ms" in expectation:
        if point.time_ms is None or not in_range(point.time_ms, expectation["time_ms"]):
            problems.append(f"{where}: at {point.time_ms} ms, expected {expectation['time_ms'][0]} to {expectation['time_ms'][1]} ms")
    for key, wanted in (("inside", True), ("outside", False)):
        if key in expectation:
            vertices, faces = point.anatomy.surface(expectation[key])
            if point.mri is None or inside(vertices, faces, point.mri) != wanted:
                problems.append(f"{where}: not {key} {expectation[key]}")
    if "distance_mm" in expectation:
        spec = expectation["distance_mm"]
        target = spec["to"]
        if point.in_frame(point.frame) is None or (isinstance(target, dict) and point.mri is None):
            problems.append(f"{where}: has no position")
        else:
            if isinstance(target, dict):
                gap = distance([1000.0 * c for c in point.mri], target["mri_mm"])
                target = f"MRI ({', '.join(f'{c:g}' for c in target['mri_mm'])}) mm"
            elif target.startswith("points:"):
                frame = point.frame
                others = [other.in_frame(frame) for other in points if other.role == target[len("points:"):]]
                own = point.in_frame(frame)
                gap = 1000.0 * min((distance(own, other) for other in others if other is not None), default=math.inf)
            elif target.startswith("dig:"):
                gap = 1000.0 * min((distance(point.head, other) for other in point.anatomy.digitizer(target[len("dig:"):])), default=math.inf)
            elif target in ("white", "pial", "orig"):
                gap = 1000.0 * min(surface_distance(*point.anatomy.hemisphere_surface(h, target), point.mri) for h in ("lh", "rh"))
            elif spec.get("to_vertex"):
                gap = 1000.0 * nearest(point.anatomy.surface(target)[0], point.mri)[1]
            else:
                gap = 1000.0 * surface_distance(*point.anatomy.surface(target), point.mri)
            if not in_range(gap, spec["range"]):
                problems.append(f"{where}: {gap:.1f} mm from {target}, expected {spec['range'][0]} to {spec['range'][1]} mm")
    if "head_mm" in expectation:
        if point.head is None:
            problems.append(f"{where}: has no position")
        else:
            mm = [1000.0 * c for c in point.head]
            values = {"x": mm[0], "y": mm[1], "z": mm[2], "abs_x": abs(mm[0])}
            for axis, bounds in expectation["head_mm"].items():
                if not in_range(values[axis], bounds):
                    problems.append(f"{where}: head {axis} {values[axis]:.0f} mm, expected {bounds[0]} to {bounds[1]} mm")
    if "same_side_as" in expectation:
        role = expectation["same_side_as"]
        reference = next((other for other in points if other.role == role and other.head is not None), None)
        if reference is None or point.head is None:
            problems.append(f"{where}: no position to compare with {role}")
        elif (point.head[0] > 0) != (reference.head[0] > 0):
            problems.append(f"{where}: on the {'right' if point.head[0] > 0 else 'left'} of the head, {role} on the other side")
    if expectation.get("layout_matches_1020_name"):
        layout = point.data.get("layout")
        side, front = ten_twenty_side(point.name)
        if layout is None or side is None:
            problems.append(f"{where}: needs a layout position and a 10-20 name")
        else:
            scale = max((abs(other.data["layout"][0]) for other in points if other.role == point.role and "layout" in other.data), default=1.0)
            if side == 0 and abs(layout[0]) > 0.1 * scale:
                problems.append(f"{where}: a midline electrode {layout[0]:.3g} off the midline")
            elif side != 0 and (layout[0] > 0) != (side > 0):
                problems.append(f"{where}: on the {'right' if layout[0] > 0 else 'left'}, its name says {'right' if side > 0 else 'left'}")
            if front is not None and (layout[1] > 0) != (front > 0):
                problems.append(f"{where}: at the {'front' if layout[1] > 0 else 'back'}, its name says {'front' if front > 0 else 'back'}")
    if "voxel_matches" in expectation:
        voxel = point.data.get("voxel")
        if voxel is None or point.mri is None:
            problems.append(f"{where}: needs a voxel and a position")
        else:
            ras = apply(point.anatomy.voxel_to_ras(expectation["voxel_matches"]), voxel)
            gap = distance(ras, [1000.0 * c for c in point.mri])
            if gap > 1.5:
                problems.append(f"{where}: voxel {voxel} is at surface RAS {tuple(round(c, 1) for c in ras)} mm, {gap:.1f} mm from the point")
    if expectation.get("layout_matches_channel"):
        layout = point.data.get("layout")
        channel = point.data.get("channel")
        if layout is None or channel is None:
            problems.append(f"{where}: needs a layout position and a channel")
        else:
            # Layouts project the sensors as measured: MEG sensors in device, electrodes in head coordinates
            native = point.anatomy.channel_native(channel)
            for axis, name in ((0, "left/right"), (1, "front/back")):
                if abs(native[axis]) > SIDE_MARGIN_M and (layout[axis] > 0) != (native[axis] > 0):
                    problems.append(f"{where}: {name} swapped on the layout")
    return problems


def check_figure(record: dict, expectation: dict, anatomy: Anatomy) -> list[str]:
    """Problems of one figure's record against its expectation."""
    points = [Point(p, record, anatomy) for p in record.get("points", [])]
    problems = [p for point in points for p in vertex_problems(point)]
    for spec in expectation.get("expect", []):
        window = spec.get("at_ms")
        selected = [p for p in points if p.role == spec["points"] and (spec.get("hemi") is None or p.hemi == spec["hemi"])
                    and (spec.get("name") is None or p.name == spec["name"])
                    and (window is None or (p.time_ms is not None and in_range(p.time_ms, window)))]
        selection = spec.get("select", "all")
        if selection in ("largest", "smallest") and selected:
            pick = max if selection == "largest" else min
            selected = [pick(selected, key=lambda p: p.value if p.value is not None else -math.inf)]
        label = f"{spec['points']}{' ' + spec['hemi'] if spec.get('hemi') else ''}"
        low, high = spec.get("count", [1, math.inf])
        if not low <= len(selected) <= high:
            problems.append(f"{len(selected)} point(s) '{label}', expected {low} to {high}")
            continue
        failures = [(p, predicate_problems(p, spec, points)) for p in selected]
        failed = [(p, f) for p, f in failures if f]
        if selected and (len(selected) - len(failed)) / len(selected) < spec.get("min_fraction", 1.0):
            shown = [m for _, f in failed[:3] for m in f]
            more = f" (and {len(failed) - 3} more)" if len(failed) > 3 else ""
            problems.append(f"{len(failed)} of {len(selected)} '{label}' fail: " + "; ".join(shown) + more)
    return problems


def load_expectations(example_dir: Path) -> dict | None:
    path = example_dir / EXPECTATIONS
    if not path.is_file():
        return None
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as error:
        raise PlacementError(f"{path}: {error}") from error


def expectation_problems(declared: dict) -> list[str]:
    """Problems of the declaration itself: every figure named once, every reason given, known warning codes."""
    problems = []
    figures = declared.get("figures", {})
    without = declared.get("no_expectation", {})
    for name in set(figures) & set(without):
        problems.append(f"figure '{name}' both has expectations and is listed without")
    for name, spec in figures.items():
        if not spec.get("expect"):
            problems.append(f"figure '{name}' lists no expectation")
        if not str(spec.get("why", "")).strip():
            problems.append(f"figure '{name}': say why the expectation holds ('why')")
    for name, reason in {**without, **declared.get("warnings", {})}.items():
        if not str(reason).strip():
            problems.append(f"'{name}' needs a reason")
    for code in declared.get("warnings", {}):
        if code not in WARNING_CODES:
            problems.append(f"unknown placement warning code '{code}'")
    return problems


def warning_counts(output: str) -> dict[str, int]:
    counts: dict[str, int] = {}
    for code in WARNING_TAG.findall(output):
        counts[code] = counts.get(code, 0) + 1
    return counts


def check_example(name: str, figures: Path, output: str, root: Path, source_dir: Path | None = None) -> list[str]:
    """The T19.4 and T19.6 problems of one example run: its placement records, expectations and warnings."""
    source_dir = source_dir if source_dir is not None else root / "src" / "examples" / name
    try:
        declared = load_expectations(source_dir)
    except PlacementError as error:
        return [str(error)]
    pngs = {figure_name(p): p for p in sorted(figures.glob("*.png"))}
    records = {figure_name(p): p for p in sorted(figures.glob(f"*{RECORD_SUFFIX}"))}
    problems = []
    main = source_dir / "main.cpp"
    spatial = main.is_file() and SPATIAL_API.search(main.read_text(encoding="utf-8", errors="replace")) is not None
    if declared is None:
        declared = {}
        if spatial or records:
            problems.append(f"places data in space but has no {EXPECTATIONS}")
    else:
        problems += expectation_problems(declared)
        listed = set(declared.get("figures", {})) | set(declared.get("no_expectation", {}))
        problems += [f"figure '{figure}' is neither expected nor listed without expectation" for figure in pngs if figure not in listed]
    figures_declared = declared.get("figures", {})
    without = declared.get("no_expectation", {})
    anatomy = Anatomy(root, declared.get("anatomy", {}))
    for figure, path in records.items():
        if figure in without:
            # No expectation of the anatomy, but its vertices and positions must still agree
            try:
                problems += [f"{figure}: {p}" for p in check_figure(json.loads(path.read_text(encoding="utf-8")), {}, anatomy)]
            except (PlacementError, json.JSONDecodeError, KeyError, TypeError, ValueError) as error:
                problems.append(f"{figure}: {type(error).__name__}: {error}")
        elif figure not in figures_declared:
            problems.append(f"figure '{figure}' has a placement record but no expectation")
    for figure, spec in figures_declared.items():
        if figure not in records:
            problems.append(f"figure '{figure}' wrote no placement record")
            continue
        try:
            record = json.loads(records[figure].read_text(encoding="utf-8"))
            figure_anatomy = Anatomy(root, {**declared.get("anatomy", {}), **spec.get("anatomy", {})}) if "anatomy" in spec else anatomy
            problems += [f"{figure}: {p}" for p in check_figure(record, spec, figure_anatomy)]
        except (PlacementError, json.JSONDecodeError, KeyError, TypeError, ValueError) as error:
            problems.append(f"{figure}: {type(error).__name__}: {error}")
    counts = warning_counts(output)
    allowed = declared.get("warnings", {})
    for code, count in sorted(counts.items()):
        if code not in allowed:
            problems.append(f"{count} placement warning(s) [placement/{code}], not expected by {EXPECTATIONS}")
    for code in allowed:
        if code not in counts:
            problems.append(f"expects placement warning [placement/{code}], which it no longer emits")
    return problems
