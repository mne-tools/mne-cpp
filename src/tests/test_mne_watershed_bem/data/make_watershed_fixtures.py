#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the mri_watershed stub outputs and the MNE-Python head BEM oracle for test_mne_watershed_bem.

ws_<name>_surface are the four surfaces mri_watershed writes (ico-2 ellipsoids in surface RAS millimetres). The
stub copies them to <subject>_<name>_surface; they are written by hand because the reference environment has no
nibabel for mne.write_surface or mne.read_surface. head_bem_reference.fif is the BEM that mne_surf2bem --id 4 makes of
the outer skin surface, computed with mne.bem._surfaces_to_bem (MNE-Python's mne_surf2bem equivalent) and the vertex
normals of mne.surface.complete_surface_info. T1.mgz is a small conformed volume for the .mgz input path.

Run from this directory: python make_watershed_fixtures.py
"""

import gzip
import struct
import sys
from pathlib import Path

import numpy as np

import mne
from mne.bem import _surfaces_to_bem
from mne.surface import _get_ico_surface, complete_surface_info

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

HERE = Path(__file__).resolve().parent
SCALE = np.array([1.0, 1.15, 0.95])
CENTER = np.array([0.5, 12.0, 30.0])
RADII = {"brain": 66.0, "inner_skull": 70.0, "outer_skull": 76.0, "outer_skin": 84.0}


def write_surface(fname, rr, tris):
    """Write a FreeSurfer triangle surface (vertices in mm) as mne.write_surface does without nibabel."""
    with open(fname, "wb") as fid:
        fid.write(b"\xff\xff\xfecreated by make_watershed_fixtures.py\n\n")
        fid.write(struct.pack(">2i", len(rr), len(tris)))
        fid.write(np.asarray(rr, ">f4").tobytes() + np.asarray(tris, ">i4").tobytes())


def write_mgz(fname, data, vox_size, mdc, c_ras):
    """Write an uchar MGH volume (format version 1), gzip-compressed; mdc rows are the x, y, z direction cosines."""
    header = struct.pack(">7i", 1, *data.shape, 1, 0, 0)
    header += struct.pack(">h", 1)
    header += struct.pack(">3f", *vox_size)
    header += struct.pack(">9f", *np.asarray(mdc, float).ravel())
    header += struct.pack(">3f", *c_ras)
    header += b"\0" * (284 - len(header))
    with gzip.GzipFile(fname, "wb", mtime=0) as fid:
        fid.write(header + np.asarray(data, ">u1").ravel(order="F").tobytes())


ico = _get_ico_surface(2)
for name, radius in RADII.items():
    rr = (CENTER + radius * SCALE * ico["rr"]).astype(np.float32).astype(float)
    write_surface(HERE / f"ws_{name}_surface", rr, ico["tris"])
    if name == "outer_skin":
        skin = dict(rr=rr, tris=ico["tris"].copy())

surfs = _surfaces_to_bem([skin], [mne.io.constants.FIFF.FIFFV_BEM_SURF_ID_HEAD], [0.3])
surf = complete_surface_info(surfs[0], copy=False, verbose=False)
del surf["sigma"]
mne.write_bem_surfaces(HERE / "head_bem_reference.fif", [surf], overwrite=True)

i, j, k = np.meshgrid(np.arange(8), np.arange(8), np.arange(8), indexing="ij")
write_mgz(HERE / "T1.mgz", (i + 2 * j + 3 * k) % 256, (32.0, 32.0, 32.0),
          [[-1, 0, 0], [0, 0, -1], [0, 1, 0]], (1.0, 2.0, 3.0))
