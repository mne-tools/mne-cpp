# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Tests for scripts/doxy2mdx/placement.py: every check of the expected anatomy fails on deliberately broken input.
"""Tests for the checks of the expected anatomy of the gallery figures (T19.4) and of placement warnings (T19.6).

Each check is shown to pass on a correct placement record and to fail on the defect it exists for: label ids used as
vertices, a missing baseline, a mirrored view or swapped hemispheres, a missing or mismatched coordinate transform,
sources off their vertices. The synthetic subject below is small enough to write in a test; the tests at the end use
the MNE sample data when it is installed.
"""

from __future__ import annotations

import gzip
import importlib.util
import json
import math
import struct
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "scripts/doxy2mdx"))
SPEC = importlib.util.spec_from_file_location("placement", REPO_ROOT / "scripts/doxy2mdx/placement.py")
placement = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(placement)

# A rigid head -> MRI transform: 30 degrees about x and (0, 20, 50) mm, so that a point in the wrong frame lands far off
ANGLE = math.radians(30.0)
HEAD_TO_MRI = [[1.0, 0.0, 0.0, 0.0], [0.0, math.cos(ANGLE), -math.sin(ANGLE), 0.02], [0.0, math.sin(ANGLE), math.cos(ANGLE), 0.05],
               [0.0, 0.0, 0.0, 1.0]]
DEVICE_TO_HEAD = [[1.0, 0.0, 0.0, 0.0], [0.0, 1.0, 0.0, 0.01], [0.0, 0.0, 1.0, 0.04], [0.0, 0.0, 0.0, 1.0]]
# Six vertices per hemisphere, in mm: 0-2 on the superior temporal gyrus, 3-5 on the frontal pole
LH = [(-50.0, -20.0, 10.0), (-52.0, -24.0, 12.0), (-48.0, -18.0, 8.0), (-10.0, 65.0, 0.0), (-12.0, 66.0, 2.0), (-8.0, 64.0, -2.0)]
RH = [(-x, y, z) for x, y, z in LH]
LABELS = ["superiortemporal"] * 3 + ["frontalpole"] * 3
# MEG sensors in device coordinates: left, right, front and back of the helmet
CHANNELS = {"MEG 0111": (-0.09, 0.0, 0.0), "MEG 1311": (0.09, 0.0, 0.0), "MEG 0511": (0.0, 0.09, 0.0), "MEG 1911": (0.0, -0.09, 0.0)}


def sphere(radius_mm: float, levels: int = 3):
    """A closed mesh of a sphere around the origin of head coordinates, in MRI coordinates: vertices in mm and triangles.

    An octahedron subdivided @p levels times, its vertices moved onto the sphere.
    """
    vertices = [(1.0, 0.0, 0.0), (-1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, -1.0, 0.0), (0.0, 0.0, 1.0), (0.0, 0.0, -1.0)]
    faces = [(0, 2, 4), (2, 1, 4), (1, 3, 4), (3, 0, 4), (2, 0, 5), (1, 2, 5), (3, 1, 5), (0, 3, 5)]
    for _ in range(levels):
        middle: dict[tuple[int, int], int] = {}

        def between(a: int, b: int) -> int:
            key = (min(a, b), max(a, b))
            if key not in middle:
                m = [(vertices[a][k] + vertices[b][k]) / 2.0 for k in range(3)]
                norm = math.sqrt(sum(c * c for c in m))
                vertices.append(tuple(c / norm for c in m))
                middle[key] = len(vertices) - 1
            return middle[key]

        refined = []
        for a, b, c in faces:
            ab, bc, ca = between(a, b), between(b, c), between(c, a)
            refined += [(a, ab, ca), (ab, b, bc), (ca, bc, c), (ab, bc, ca)]
        faces = refined
    center = placement.apply(HEAD_TO_MRI, (0.0, 0.0, 0.0))
    return [tuple(1000.0 * center[k] + radius_mm * v[k] for k in range(3)) for v in vertices], faces


def write_surface(path: Path, vertices, faces) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    data = b"\xff\xff\xfe" + b"created by test_placement\n\n" + struct.pack(">ii", len(vertices), len(faces))
    data += struct.pack(f">{3 * len(vertices)}f", *[c for v in vertices for c in v])
    data += struct.pack(f">{3 * len(faces)}i", *[i for f in faces for i in f])
    path.write_bytes(data)


def write_annotation(path: Path, labels: list[str]) -> None:
    """A FreeSurfer annotation with a colour table of version 2."""
    names = sorted(set(labels))
    colors = {name: (10 * (k + 1), 20, 30) for k, name in enumerate(names)}
    data = struct.pack(">i", len(labels))
    for vertex, name in enumerate(labels):
        r, g, b = colors[name]
        data += struct.pack(">ii", vertex, r + (g << 8) + (b << 16))
    data += struct.pack(">iii", 1, -2, len(names))
    data += struct.pack(">i", 5) + b"ctab\x00"
    data += struct.pack(">i", len(names))
    for k, name in enumerate(names):
        encoded = name.encode() + b"\x00"
        data += struct.pack(">ii", k, len(encoded)) + encoded + struct.pack(">iiii", *colors[name], 0)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def fiff_tag(kind: int, kind_type: int, data: bytes) -> bytes:
    return struct.pack(">iiii", kind, kind_type, len(data), 0) + data


def coord_trans(source: int, target: int, matrix) -> bytes:
    inverse = placement.invert(matrix)
    values = [matrix[r][c] for r in range(3) for c in range(3)] + [matrix[r][3] for r in range(3)]
    values += [inverse[r][c] for r in range(3) for c in range(3)] + [inverse[r][3] for r in range(3)]
    return fiff_tag(222, 35, struct.pack(">ii24f", source, target, *values))


def write_fiff(path: Path, transforms=(), channels=(), digitizer=()) -> None:
    data = fiff_tag(100, 31, bytes(20))  # FIFF_FILE_ID
    for source, target, matrix in transforms:
        data += coord_trans(source, target, matrix)
    for number, (name, kind, r0) in enumerate(channels):
        data += fiff_tag(203, 30, struct.pack(">iiiffi12fii16s", number, number, kind, 1.0, 1.0, 3012, *r0, *([0.0] * 9), 112, 0,
                                              name.encode().ljust(16, b"\x00")))
    for kind, ident, r in digitizer:
        data += fiff_tag(213, 33, struct.pack(">ii3f", kind, ident, *r))
    path.write_bytes(data)


def write_mgz(path: Path) -> None:
    """A 256^3 conformed volume of 1 mm voxels (LIA), whose voxel to surface RAS transform is FreeSurfer's torig."""
    header = struct.pack(">7ih", 1, 256, 256, 256, 1, 0, 0, 1) + struct.pack(">3f", 1.0, 1.0, 1.0)
    header += struct.pack(">9f", -1.0, 0.0, 0.0, 0.0, 0.0, -1.0, 0.0, 1.0, 0.0) + struct.pack(">3f", 0.0, 0.0, 0.0)
    path.parent.mkdir(parents=True, exist_ok=True)
    with gzip.open(path, "wb") as stream:
        stream.write(header.ljust(284, b"\x00"))


def subject(root: Path) -> dict:
    """Writes the synthetic subject, transform and measurement below root; returns the anatomy of an expectation."""
    sample = root / "subjects" / "sample"
    write_surface(sample / "surf" / "lh.white", LH, [(0, 1, 2), (3, 4, 5)])
    write_surface(sample / "surf" / "rh.white", RH, [(0, 2, 1), (3, 5, 4)])
    for hemi in ("lh", "rh"):
        write_surface(sample / "surf" / f"{hemi}.pial", LH if hemi == "lh" else RH, [(0, 1, 2), (3, 4, 5)])
        write_annotation(sample / "label" / f"{hemi}.aparc.annot", LABELS)
    write_surface(sample / "bem" / "inner_skull.surf", *sphere(80.0))
    write_surface(sample / "bem" / "outer_skin.surf", *sphere(100.0))
    write_mgz(sample / "mri" / "T1.mgz")
    write_fiff(root / "trans.fif", [(4, 5, HEAD_TO_MRI)])
    write_fiff(root / "raw.fif", [(1, 4, DEVICE_TO_HEAD)], [(name, 1, r0) for name, r0 in CHANNELS.items()],
               [(2, 1, (0.08, 0.02, 0.03)), (2, 2, (-0.08, 0.02, 0.03)), (4, 1, (0.0, 0.1, 0.0))])
    return {"subjects_dir": "subjects", "subject": "sample", "trans": "trans.fif", "info": "raw.fif"}


def mm(point) -> list[float]:
    return [c / 1000.0 for c in point]


def record(points, frame="mri", time_ms=None) -> dict:
    data = {"format": "mne-cpp-figure-placement/1", "frame": frame, "surface": "white", "points": points}
    if time_ms is not None:
        data["time_ms"] = time_ms
    return data


class PlacementTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.spec = subject(self.root)
        self.anatomy = placement.Anatomy(self.root, self.spec)

    def tearDown(self):
        self.tmp.cleanup()

    def check(self, points, expect, frame="mri", time_ms=None):
        return placement.check_figure(record(points, frame, time_ms), {"expect": expect}, self.anatomy)

    def assert_fails(self, problems, text):
        self.assertTrue(problems, "the broken input passed")
        self.assertIn(text, " ".join(problems))

    # -- Readers --------------------------------------------------------------------------------------------------------

    def test_readers_return_what_was_written(self):
        vertices, faces = placement.read_surface(self.root / "subjects/sample/surf/lh.white")
        self.assertEqual(len(vertices), 6)
        self.assertEqual(faces[1], (3, 4, 5))
        self.assertAlmostEqual(vertices[1][1], -0.024)
        self.assertEqual(placement.read_annotation(self.root / "subjects/sample/label/lh.aparc.annot"), LABELS)
        info = placement.read_fiff(self.root / "raw.fif")
        self.assertEqual(set(info["channels"]), set(CHANNELS))
        self.assertEqual(info["transforms"][0][:2], (1, 4))
        self.assertEqual(len(info["digitizer"]), 3)
        tkr = placement.read_mgh_tkr(self.root / "subjects/sample/mri/T1.mgz")
        self.assertEqual(placement.apply(tkr, (128, 128, 128)), (0.0, 0.0, 0.0))
        self.assertEqual(placement.apply(tkr, (100, 128, 128)), (28.0, 0.0, 0.0))  # columns run to the left

    # -- Vertices and labels: label ids as vertices, swapped hemispheres -----------------------------------------------

    def test_label_of_the_peak(self):
        expect = [{"points": "peak", "hemi": "lh", "count": [1, 1], "label": {"atlas": "aparc", "in": ["superiortemporal"]}}]
        self.assertEqual(self.check([{"role": "peak", "hemi": "lh", "vertex": 1}], expect), [])
        # A cluster's label id used as its vertex lands on another label
        self.assert_fails(self.check([{"role": "peak", "hemi": "lh", "vertex": 4}], expect), "frontalpole")

    def test_label_id_out_of_the_surface(self):
        self.assert_fails(self.check([{"role": "peak", "hemi": "lh", "vertex": 1639705}], []), "no such vertex")

    def test_hemispheres_swapped(self):
        expect = [{"points": "peak", "hemi": "lh", "count": [1, 1]}, {"points": "peak", "hemi": "rh", "count": [1, 1]}]
        self.assertEqual(self.check([{"role": "peak", "hemi": "lh", "vertex": 0}, {"role": "peak", "hemi": "rh", "vertex": 0}], expect), [])
        self.assert_fails(self.check([{"role": "peak", "hemi": "rh", "vertex": 0}, {"role": "peak", "hemi": "rh", "vertex": 1}], expect),
                          "0 point(s) 'peak lh'")

    def test_position_on_its_vertex(self):
        self.assertEqual(self.check([{"role": "source", "hemi": "lh", "vertex": 2, "position": mm(LH[2])}], []), [])
        # The position of another vertex: a source index or label id taken for the vertex
        self.assert_fails(self.check([{"role": "source", "hemi": "lh", "vertex": 2, "position": mm(LH[0])}], []), "from that vertex")
        # The right position, but claimed in the wrong frame
        self.assert_fails(self.check([{"role": "source", "hemi": "lh", "vertex": 2, "position": mm(LH[2])}], [], frame="head"),
                          "wrong coordinate frame")

    def test_label_is_name(self):
        expect = [{"points": "parcel", "label_is_name": "aparc"}]
        self.assertEqual(self.check([{"role": "parcel", "hemi": "rh", "vertex": 4, "name": "frontalpole"}], expect), [])
        self.assert_fails(self.check([{"role": "parcel", "hemi": "rh", "vertex": 4, "name": "superiortemporal"}], expect), "drawn as")

    def test_label_of_a_free_point(self):
        expect = [{"points": "field_max", "label": {"atlas": "aparc", "in": ["superiortemporal"]}}]
        self.assertEqual(self.check([{"role": "field_max", "position": mm((-60.0, -22.0, 11.0))}], expect), [])
        self.assert_fails(self.check([{"role": "field_max", "position": mm((-10.0, 70.0, 0.0))}], expect), "frontalpole")

    # -- Time and values: a missing baseline ---------------------------------------------------------------------------

    def test_time_value_and_channel_of_the_peak(self):
        expect = [{"points": "peak", "count": [1, 1], "time_ms": [78, 86], "value": [220, 236], "channel_in": ["MEG 1311"]}]
        self.assertEqual(self.check([{"role": "peak", "channel": "MEG 1311", "value": 228.0}], expect, time_ms=82.0), [])
        # Without the baseline the DC offsets move the peak to another sensor and time and raise it
        broken = self.check([{"role": "peak", "channel": "MEG 0111", "value": 279.0}], expect, time_ms=78.0 - 30.0)
        for text in ("at 48.0 ms", "value 279.0", "at channel MEG 0111"):
            self.assert_fails(broken, text)

    def test_select_largest_and_time_window(self):
        points = [{"role": "fit", "position": [0.03, 0.02, 0.07], "time_ms": 100.0, "value": 0.9},
                  {"role": "fit", "position": [0.09, -0.04, 0.0], "time_ms": 200.0, "value": 0.1},
                  {"role": "true_dipole", "position": [0.03, 0.02, 0.07]}]
        near = {"to": "points:true_dipole", "range": [0, 5]}
        self.assertEqual(self.check(points, [{"points": "fit", "at_ms": [85, 115], "count": [1, 1], "distance_mm": near}], frame="head"), [])
        self.assertEqual(self.check(points, [{"points": "fit", "select": "largest", "distance_mm": near}], frame="head"), [])
        self.assert_fails(self.check(points, [{"points": "fit", "select": "smallest", "distance_mm": near}], frame="head"), "from points:true_dipole")

    # -- Frames and transforms: sensors over the helmet region, a missing transform --------------------------------------

    def test_sensors_over_the_scalp(self):
        expect = [{"points": "sensor", "outside": "bem/outer_skin.surf", "distance_mm": {"to": "bem/outer_skin.surf", "range": [15, 50]}}]
        # 125 mm from the centre of the head, 25 mm over the scalp, in head coordinates and moved into MRI coordinates
        head = [0.0, 0.0, 0.125]
        mri = list(placement.apply(HEAD_TO_MRI, head))
        self.assertEqual(self.check([{"role": "sensor", "position": head}], expect, frame="head"), [])
        self.assertEqual(self.check([{"role": "sensor", "position": mri}], expect), [])
        # Left in head coordinates but drawn on the MRI surface: without the head -> MRI transform it sinks into the head
        self.assert_fails(self.check([{"role": "sensor", "position": head}], expect), "not outside bem/outer_skin.surf")
        # Drawn 10 mm above the head, as a sensor in the wrong frame or of a wrong helmet
        self.assert_fails(self.check([{"role": "sensor", "position": [0.0, 0.0, 0.11]}], expect, frame="head"), "from bem/outer_skin.surf")

    def test_channel_positions_need_dev_head_t(self):
        position = self.anatomy.channel_head("MEG 0511")
        self.assertEqual(tuple(round(c, 6) for c in position), (0.0, 0.1, 0.04))
        write_fiff(self.root / "raw.fif", [], [(name, 1, r0) for name, r0 in CHANNELS.items()])
        anatomy = placement.Anatomy(self.root, self.spec)
        with self.assertRaisesRegex(placement.PlacementError, "no device -> head transform"):
            anatomy.channel_head("MEG 0511")

    def test_missing_transform_file(self):
        write_fiff(self.root / "trans.fif")
        anatomy = placement.Anatomy(self.root, self.spec)
        rec = record([{"role": "sensor", "position": [0.0, 0.0, 0.1]}], frame="head")
        with self.assertRaisesRegex(placement.PlacementError, "no head <-> MRI transform"):
            placement.check_figure(rec, {"expect": [{"points": "sensor", "inside": "bem/outer_skin.surf"}]}, anatomy)

    def test_inside_and_outside(self):
        expect = [{"points": "dipole", "inside": "bem/inner_skull.surf"}, {"points": "sensor", "outside": "bem/outer_skin.surf"}]
        good = [{"role": "dipole", "position": [0.01, -0.02, 0.03]}, {"role": "sensor", "position": [0.0, 0.0, 0.12]}]
        self.assertEqual(self.check(good, expect, frame="head"), [])
        broken = [{"role": "dipole", "position": [0.09, 0.0, 0.0]}, {"role": "sensor", "position": [0.0, 0.0, 0.05]}]
        problems = self.check(broken, expect, frame="head")
        self.assert_fails(problems, "not inside bem/inner_skull.surf")
        self.assert_fails(problems, "not outside bem/outer_skin.surf")

    def test_head_coordinates_and_sides(self):
        expect = [{"points": "field_max", "head_mm": {"abs_x": [60, 140]}, "same_side_as": "dipole"}]
        good = [{"role": "dipole", "position": [0.05, 0.0, 0.05]}, {"role": "field_max", "position": [0.09, 0.01, 0.04]}]
        self.assertEqual(self.check(good, expect, frame="head"), [])
        # Mirrored left-right: the extremum on the other side of the head
        mirrored = [good[0], {"role": "field_max", "position": [-0.09, 0.01, 0.04]}]
        self.assert_fails(self.check(mirrored, expect, frame="head"), "on the left of the head")
        on_top = [good[0], {"role": "field_max", "position": [0.01, 0.0, 0.12]}]
        self.assert_fails(self.check(on_top, expect, frame="head"), "head abs_x 10 mm")

    def test_layout_matches_channel(self):
        expect = [{"points": "sensor", "layout_matches_channel": True}]
        layout = {"MEG 0111": [-40.0, 0.0], "MEG 1311": [40.0, 0.0], "MEG 0511": [0.0, 40.0], "MEG 1911": [0.0, -40.0]}
        good = [{"role": "sensor", "channel": name, "layout": xy} for name, xy in layout.items()]
        self.assertEqual(self.check(good, expect), [])
        mirrored = [{"role": "sensor", "channel": name, "layout": [-x, y]} for name, (x, y) in layout.items()]
        self.assert_fails(self.check(mirrored, expect), "left/right swapped")
        upside_down = [{"role": "sensor", "channel": name, "layout": [x, -y]} for name, (x, y) in layout.items()]
        self.assert_fails(self.check(upside_down, expect), "front/back swapped")

    def test_layout_matches_1020_name(self):
        expect = [{"points": "electrode", "layout_matches_1020_name": True}]
        layout = {"Fp1": [-30.0, 90.0], "Fp2": [30.0, 90.0], "Cz": [0.0, 0.0], "T8": [90.0, 0.0], "O1": [-30.0, -90.0], "Oz": [0.0, -95.0]}
        good = [{"role": "electrode", "name": name, "layout": xy} for name, xy in layout.items()]
        self.assertEqual(self.check(good, expect), [])
        mirrored = [{"role": "electrode", "name": name, "layout": [-x, y]} for name, (x, y) in layout.items()]
        self.assert_fails(self.check(mirrored, expect), "its name says left")
        upside_down = [{"role": "electrode", "name": name, "layout": [x, -y]} for name, (x, y) in layout.items()]
        self.assert_fails(self.check(upside_down, expect), "its name says front")

    def test_distance_to_the_digitizer(self):
        expect = [{"points": "fitted_coil", "distance_mm": {"to": "dig:hpi", "range": [0, 5]}}]
        self.assertEqual(self.check([{"role": "fitted_coil", "position": [0.081, 0.021, 0.03]}], expect, frame="head"), [])
        # Coils left in device coordinates: dev_head_t is missing
        device = list(placement.apply(placement.invert(DEVICE_TO_HEAD), (0.08, 0.02, 0.03)))
        self.assert_fails(self.check([{"role": "fitted_coil", "position": device}], expect, frame="head"), "from dig:hpi")

    def test_distance_to_an_oracle_position(self):
        expect = [{"points": "MEG", "hemi": "lh", "distance_mm": {"to": {"mri_mm": list(LH[1])}, "range": [0, 5]}}]
        self.assertEqual(self.check([{"role": "MEG", "hemi": "lh", "vertex": 0}], expect), [])
        self.assert_fails(self.check([{"role": "MEG", "hemi": "lh", "vertex": 4}], expect), "from MRI (-52, -24, 12) mm")

    def test_voxel_matches(self):
        expect = [{"points": "cursor", "voxel_matches": "mri/T1.mgz"}]
        ras = (-43.0, -15.0, 35.0)  # voxel (171, 93, 113) of a conformed volume
        self.assertEqual(self.check([{"role": "cursor", "position": mm(ras), "voxel": [171, 93, 113]}], expect), [])
        # Voxel axes taken in the wrong order
        self.assert_fails(self.check([{"role": "cursor", "position": mm(ras), "voxel": [171, 113, 93]}], expect), "from the point")

    def test_count_and_fraction(self):
        expect = [{"points": "kept", "count": [3, 3], "inside": "bem/inner_skull.surf", "min_fraction": 0.6}]
        points = [{"role": "kept", "position": [0.0, 0.0, 0.0]}, {"role": "kept", "position": [0.01, 0.0, 0.0]},
                  {"role": "kept", "position": [0.2, 0.0, 0.0]}]
        self.assertEqual(self.check(points, expect, frame="head"), [])
        self.assert_fails(self.check(points[:2], expect, frame="head"), "2 point(s) 'kept', expected 3 to 3")
        self.assert_fails(self.check([points[0], points[2], points[2]], expect, frame="head"), "2 of 3 'kept' fail")

    # -- Examples: declarations, records and warnings -------------------------------------------------------------------

    def example(self, declared, main_cpp="int main() {}\n"):
        source = self.root / "src" / "ex_demo"
        source.mkdir(parents=True, exist_ok=True)
        (source / "main.cpp").write_text(main_cpp, encoding="utf-8")
        if declared is not None:
            (source / "expected_anatomy.json").write_text(json.dumps({"anatomy": self.spec, **declared}), encoding="utf-8")
        figures = self.root / "figures"
        if figures.exists():
            for old in figures.iterdir():
                old.unlink()
        figures.mkdir(exist_ok=True)
        return source, figures

    def run_example(self, declared, records=None, pngs=("01_source_estimate.png",), output="", main_cpp="int main() {}\n"):
        source, figures = self.example(declared, main_cpp)
        for png in pngs:
            (figures / png).write_bytes(b"")
        for name, data in (records or {}).items():
            (figures / name).write_text(json.dumps(data), encoding="utf-8")
        return placement.check_example("ex_demo", figures, output, self.root, source)

    def test_example_with_its_expectations(self):
        good = record([{"role": "peak", "hemi": "lh", "vertex": 0}])
        declared = {"figures": {"source_estimate": {"why": "auditory", "expect": [
            {"points": "peak", "label": {"atlas": "aparc", "in": ["superiortemporal"]}}]}}}
        self.assertEqual(self.run_example(declared, {"01_source_estimate.placement.json": good}), [])
        broken = record([{"role": "peak", "hemi": "lh", "vertex": 5}])
        self.assert_fails(self.run_example(declared, {"01_source_estimate.placement.json": broken}), "source_estimate: 1 of 1 'peak' fail")
        self.assert_fails(self.run_example(declared, {}), "wrote no placement record")

    def test_example_without_expectations(self):
        rec = {"01_source_estimate.placement.json": record([{"role": "peak", "hemi": "lh", "vertex": 0}])}
        self.assert_fails(self.run_example(None, rec), "has no expected_anatomy.json")
        self.assert_fails(self.run_example(None, {}, main_cpp="BrainSnapshot snapshot;\n"), "places data in space")
        self.assert_fails(self.run_example({"figures": {}}, rec), "neither expected nor listed")
        self.assert_fails(self.run_example({"no_expectation": {"source_estimate": ""}}, rec), "needs a reason")
        self.assert_fails(self.run_example({"figures": {"source_estimate": {"expect": [{"points": "peak"}]}}}, rec), "say why")

    def test_no_expectation_still_checks_vertices(self):
        declared = {"no_expectation": {"source_estimate": "no ground truth"}}
        self.assertEqual(self.run_example(declared, {"01_source_estimate.placement.json": record([{"role": "dipole", "hemi": "rh", "vertex": 3}])}), [])
        self.assert_fails(self.run_example(declared, {"01_source_estimate.placement.json": record([{"role": "dipole", "hemi": "rh", "vertex": 99}])}),
                          "no such vertex")

    def test_placement_warnings(self):
        declared = {"no_expectation": {"source_estimate": "a picture"}}
        output = "Cluster 43 / 76 Medial_wall...\n[placement/empty-cluster] failed! Label contains no sources.\n"
        self.assert_fails(self.run_example(declared, output=output), "1 placement warning(s) [placement/empty-cluster]")
        allowed = {**declared, "warnings": {"empty-cluster": "the medial wall holds no source"}}
        self.assertEqual(self.run_example(allowed, output=output), [])
        self.assert_fails(self.run_example(allowed, output="no warning\n"), "which it no longer emits")
        self.assert_fails(self.run_example({**declared, "warnings": {"off-by-one": "?"}}), "unknown placement warning code")
        self.assertEqual(placement.warning_counts(2 * output + output.replace("empty-cluster", "missing-transform")),
                         {"empty-cluster": 2, "missing-transform": 1})

    def test_every_library_code_is_known(self):
        header = (REPO_ROOT / "src/libs/mne/base/placement_issue.h").read_text(encoding="utf-8")
        self.assertEqual(sorted(set(placement.WARNING_TAG.findall(header))), sorted(placement.WARNING_CODES))


SAMPLE = REPO_ROOT / "resources/data/MNE-sample-data"


@unittest.skipUnless((SAMPLE / "subjects/sample/surf/lh.white").is_file(), "needs the MNE sample data")
class SampleDataTests(unittest.TestCase):
    """The expectations of real examples against records from correct and deliberately broken computations."""

    def expectation(self, example: str, figure: str):
        declared = json.loads((REPO_ROOT / "src/examples" / example / "expected_anatomy.json").read_text(encoding="utf-8"))
        return declared["figures"][figure], placement.Anatomy(REPO_ROOT, declared["anatomy"])

    def test_auditory_source_estimate(self):
        spec, anatomy = self.expectation("ex_inverse_mne_raw", "source_estimate")
        # MNE-Python's dSPM of the same data at 102 ms: lh superior temporal, rh transverse temporal
        good = [{"role": "peak_source", "hemi": "lh", "vertex": 70819}, {"role": "peak", "hemi": "lh", "vertex": 69482},
                {"role": "peak", "hemi": "rh", "vertex": 76482}]
        self.assertEqual(placement.check_figure(record(good, time_ms=101.6), spec, anatomy), [])
        # Label ids of a clustered source space used as vertices: an aparc.a2009s label id is no vertex
        ids = [dict(p, vertex=1639705) for p in good]
        self.assertIn("no such vertex", " ".join(placement.check_figure(record(ids, time_ms=101.6), spec, anatomy)))
        # Source indices used as vertices land anywhere on the cortex
        indices = [dict(p, vertex=v) for p, v in zip(good, (1234, 2345, 3456))]
        self.assertIn("expected one of superiortemporal", " ".join(placement.check_figure(record(indices, time_ms=101.6), spec, anatomy)))
        # Before the stimulus, as the peak of an estimate without baseline may be
        self.assertIn("at -50.0 ms", " ".join(placement.check_figure(record(good, time_ms=-50.0), spec, anatomy)))

    def test_magnetometers_without_the_head_to_mri_transform(self):
        spec, anatomy = self.expectation("ex_interpolation", "field_on_head")
        names = [name for name, (kind, _) in anatomy._info["channels"].items() if kind == 1 and name.endswith("1")]
        head = [anatomy.channel_head(name) for name in names]
        to_mri = anatomy.to_mri("head")
        sensors = [{"role": "sensor", "position": list(placement.apply(to_mri, p))} for p in head]
        extrema = [{"role": "field_max", "position": list(placement.apply(to_mri, (0.096, 0.064, 0.040))), "value": 4.5e-13},
                   {"role": "field_min", "position": list(placement.apply(to_mri, (0.085, -0.018, 0.119))), "value": -4.2e-13}]
        only = {"expect": [e for e in spec["expect"] if e["points"] == "sensor"]}
        self.assertEqual(placement.check_figure(record(sensors + extrema, time_ms=90.0), only, anatomy), [])
        # The sensors left in head coordinates on the MRI scalp, as before P18
        unmoved = [{"role": "sensor", "position": list(p)} for p in head]
        self.assertIn("from bem/outer_skin.surf", " ".join(placement.check_figure(record(unmoved), only, anatomy)))
        # The sensors left in device coordinates: dev_head_t not applied
        device = [{"role": "sensor", "position": list(placement.apply(to_mri, anatomy._info["channels"][name][1]))} for name in names]
        self.assertIn("from bem/outer_skin.surf", " ".join(placement.check_figure(record(device), only, anatomy)))

    def test_gradiometer_amplitude_without_baseline(self):
        spec, anatomy = self.expectation("ex_evoked_grad_amp", "grad_amp")
        peak = {"expect": [e for e in spec["expect"] if e["points"] == "peak"]}
        # MNE-Python: with the baseline -200 to 0 ms 228 fT/cm at MEG 1332, 82 ms; without it 279 fT/cm at MEG 1322, 78 ms
        self.assertEqual(placement.check_figure(record([{"role": "peak", "channel": "MEG 1332", "value": 228.1}], time_ms=82.0), peak, anatomy), [])
        problems = " ".join(placement.check_figure(record([{"role": "peak", "channel": "MEG 1322", "value": 279.0}], time_ms=78.0), peak, anatomy))
        self.assertIn("at channel MEG 1322", problems)
        self.assertIn("value 279.0", problems)


if __name__ == "__main__":
    unittest.main()
