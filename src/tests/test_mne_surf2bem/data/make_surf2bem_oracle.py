#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the input surfaces and the MNE-Python BEM oracles for test_mne_surf2bem.

brain.surf, skull.surf and head.surf are nested ico-2 ellipsoids (FreeSurfer surfaces in millimetres, written by hand:
the reference environment has no nibabel). three_layer_reference.fif is what mne.bem._surfaces_to_bem, MNE-Python's
port of mne_surf2bem, makes of them with ids 1/3/4 and three different conductivities, with the vertex normals of
mne.surface.complete_surface_info. head_numbered.tri is the head in the numbered, clockwise layout of
mri_make_bem_surfaces and head_plain.tri the same head with plain counterclockwise lines; tri_reference.fif is
mne.read_tri(swap=True) of the former as a one-layer head BEM. shift_reference.fif is that head with every vertex
moved 5 mm along its normal, as MNE-C's --shift does (MNE-Python does not implement shifting), and normals recomputed.

Run from this directory: python make_surf2bem_oracle.py
"""

import struct
import sys
from pathlib import Path

import numpy as np

import mne
from mne.bem import _surfaces_to_bem
from mne.io.constants import FIFF
from mne.surface import _get_ico_surface, complete_surface_info

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

HERE = Path(__file__).resolve().parent
SCALE = np.array([1.0, 1.15, 0.95])
CENTER = np.array([2.0, -8.5, 35.0])
LAYERS = [("brain", 70.0, FIFF.FIFFV_BEM_SURF_ID_BRAIN, 0.33),
          ("skull", 76.0, FIFF.FIFFV_BEM_SURF_ID_SKULL, 0.0042),
          ("head", 84.0, FIFF.FIFFV_BEM_SURF_ID_HEAD, 0.31)]
SHIFT_MM = 5.0


def write_surface(fname, rr, tris):
    """Write a FreeSurfer triangle surface (vertices in mm)."""
    with open(fname, "wb") as fid:
        fid.write(b"\xff\xff\xfecreated by make_surf2bem_oracle.py\n\n")
        fid.write(struct.pack(">2i", len(rr), len(tris)))
        fid.write(np.asarray(rr, ">f4").tobytes() + np.asarray(tris, ">i4").tobytes())


def write_tri(fname, rr, tris, numbered):
    """Write an ASCII triangle file, 1-based, with or without running numbers."""
    with open(fname, "w") as fid:
        fid.write(f"{len(rr):5d}\n")
        for k, (x, y, z) in enumerate(rr):
            fid.write((f"{k + 1:5d}" if numbered else "") + f"{x:10.4f}{y:10.4f}{z:10.4f}\n")
        fid.write(f"{len(tris):5d}\n")
        for k, tri in enumerate(tris):
            fid.write((f"{k + 1:5d}" if numbered else "") + "".join(f"{v + 1:5d}" for v in tri) + "\n")


def with_normals(surfs):
    return [complete_surface_info(surf, copy=False, verbose=False) for surf in surfs]


ico = _get_ico_surface(2)
surfs, ids, sigmas = [], [], []
for name, radius, id_, sigma in LAYERS:
    rr = (CENTER + radius * SCALE * ico["rr"]).astype(np.float32).astype(float)
    write_surface(HERE / f"{name}.surf", rr, ico["tris"])
    surfs.append(dict(rr=rr, tris=ico["tris"].copy()))
    ids.append(id_)
    sigmas.append(sigma)
    if name == "head":
        write_tri(HERE / "head_numbered.tri", rr, ico["tris"][:, [0, 2, 1]], numbered=True)
        write_tri(HERE / "head_plain.tri", rr, ico["tris"], numbered=False)

mne.write_bem_surfaces(HERE / "three_layer_reference.fif",
                       with_normals(_surfaces_to_bem(surfs, ids, sigmas)), overwrite=True)

nodes, tris = mne.read_tri(HERE / "head_numbered.tri", swap=True, verbose=False)
head = with_normals(_surfaces_to_bem([dict(rr=nodes, tris=tris)], [FIFF.FIFFV_BEM_SURF_ID_HEAD], [0.3]))
for surf in head:
    del surf["sigma"]
mne.write_bem_surfaces(HERE / "tri_reference.fif", head, overwrite=True)

shifted = dict(rr=head[0]["rr"] + SHIFT_MM / 1000.0 * head[0]["nn"], tris=head[0]["tris"],
               id=head[0]["id"], coord_frame=head[0]["coord_frame"], np=head[0]["np"], ntri=head[0]["ntri"])
mne.write_bem_surfaces(HERE / "shift_reference.fif", with_normals([shifted]), overwrite=True)
