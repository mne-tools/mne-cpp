#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the FreeSurfer stub outputs and the MNE-Python surface oracle for test_mne_flash_bem.

<surface>.tri are the triangulations mri_make_bem_surfaces writes: numbered vertices in surface RAS millimetres and
numbered triangles in clockwise order, in its "%5d%10.4f%10.4f%10.4f" layout. <surface>.surf is what
mne.bem.make_flash_bem makes of them: mne.read_tri(swap=True), written as a FreeSurfer surface in millimetres
(by hand: the reference environment has no nibabel for mne.write_surface). volume.mgz stands for every volume the
stubbed mri_convert, mri_ms_fitparms, mri_synthesize, mri_average and fsl_rigid_register produce.

Run from this directory: python make_flash_fixtures.py
"""

import gzip
import struct
import sys
from pathlib import Path

import numpy as np

import mne
from mne.surface import _get_ico_surface

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

HERE = Path(__file__).resolve().parent
SCALE = np.array([1.0, 1.15, 0.95])
CENTER = np.array([-1.25, 10.5, 28.0])
RADII = {"inner_skull": 70.0, "outer_skull": 76.0, "outer_skin": 84.0}


def write_tri(fname, rr, tris):
    """Write an ASCII triangle file as mri_make_bem_surfaces does (1-based, numbered lines)."""
    with open(fname, "w") as fid:
        fid.write(f"{len(rr):5d}\n")
        for k, (x, y, z) in enumerate(rr):
            fid.write(f"{k + 1:5d}{x:10.4f}{y:10.4f}{z:10.4f}\n")
        fid.write(f"{len(tris):5d}\n")
        for k, tri in enumerate(tris):
            fid.write(f"{k + 1:5d}" + "".join(f"{v + 1:5d}" for v in tri) + "\n")


def write_surface(fname, rr, tris):
    """Write a FreeSurfer triangle surface (vertices in mm)."""
    with open(fname, "wb") as fid:
        fid.write(b"\xff\xff\xfecreated by make_flash_fixtures.py\n\n")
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
    rr = CENTER + radius * SCALE * ico["rr"]
    write_tri(HERE / f"{name}.tri", rr, ico["tris"][:, [0, 2, 1]])
    nodes, tris = mne.read_tri(HERE / f"{name}.tri", swap=True, verbose=False)
    write_surface(HERE / f"{name}.surf", nodes, tris)

i, j, k = np.meshgrid(np.arange(8), np.arange(8), np.arange(8), indexing="ij")
write_mgz(HERE / "volume.mgz", (5 * i + j + 7 * k) % 256, (32.0, 32.0, 32.0),
          [[-1, 0, 0], [0, 0, -1], [0, 1, 0]], (0.0, 0.0, 0.0))
