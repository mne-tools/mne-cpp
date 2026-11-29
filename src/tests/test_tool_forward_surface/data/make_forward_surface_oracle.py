#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the inputs and MNE-Python oracles for test_tool_forward_surface.

The reference environment has no nibabel, so FreeSurfer surfaces are written and read by the small helpers below;
mne.morph_map reads them through read_fs_surface as well.

sphere_fit: a bumpy ellipsoid as a FreeSurfer surface (mm) and as a one-layer BEM (m). sphere_fit_reference.txt
    holds the geometric least-squares sphere (centre and radius minimising the variance of the distances, the cost
    of MNE-C's fit_sphere_to_points, solved with scipy) and mne.bem._fit_sphere's algebraic fit.
subjects/: subject "from" (ico-3 spheres) and "to" (ico-4 spheres and an lh.white), randomly rotated per hemisphere.
    from-to-morph.fif is mne.morph_map._make_morph_map in both directions, written by _write_morph_map.
    lh.input.label is a patch of "from"; morphed-lh.label is the label mne_morph_labels documents: the vertices of
    "to" nearest (scipy KD-tree on lh.sphere.reg) to the label's vertices, at their lh.white positions.
volume: vol_bem.fif holds a head and an inner skull surface; vol-src-reference.fif is
    mne.setup_volume_source_space(pos=VOL_GRID, mindist=VOL_MINDIST, exclude=VOL_EXCLUDE) inside the inner skull.
forward: fwd_meas.fif has 12 MEG and 6 EEG channels of the sample data, the device-to-head transform and nothing
    else; fwd-src.fif is a discrete source space of 8 points. fwd_a-fwd.fif is mne.make_forward_solution with the
    sphere model of FWD_ORIGIN_A (head radius 90 mm), fwd_b-fwd.fif the same with FWD_ORIGIN_B, avg-fwd.fif
    mne.average_forward_solutions of the two with weights 1 and 3.

Run from this directory with the MNE sample data in ~/mne_data: python make_forward_surface_oracle.py
"""

import struct
import sys
from pathlib import Path

import numpy as np
from scipy.optimize import least_squares
from scipy.spatial import cKDTree
from scipy.spatial.transform import Rotation

import mne
import mne.morph_map
from mne.bem import _fit_sphere
from mne.io.constants import FIFF
from mne.surface import _get_ico_surface, complete_surface_info

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

HERE = Path(__file__).resolve().parent
VOL_GRID, VOL_MINDIST, VOL_EXCLUDE = 0.02, 0.005, 0.011
FWD_ORIGIN_A = (0.0, 0.0, 0.04)
FWD_ORIGIN_B = (0.004, -0.003, 0.045)


def write_fs_surface(fname, rr_mm, tris):
    fname.parent.mkdir(parents=True, exist_ok=True)
    with open(fname, "wb") as fid:
        fid.write(b"\xff\xff\xfecreated by make_forward_surface_oracle.py\n\n")
        fid.write(struct.pack(">2i", len(rr_mm), len(tris)))
        fid.write(np.asarray(rr_mm, ">f4").tobytes() + np.asarray(tris, ">i4").tobytes())


def read_fs_surface(fname, verbose=None):
    with open(fname, "rb") as fid:
        data = fid.read()
    start = data.index(b"\n\n") + 2
    nv, nt = struct.unpack(">2i", data[start:start + 8])
    rr = np.frombuffer(data, ">f4", nv * 3, start + 8).reshape(nv, 3).astype(float)
    tris = np.frombuffer(data, ">i4", nt * 3, start + 8 + 12 * nv).reshape(nt, 3).astype(int)
    return rr, tris


mne.morph_map.read_surface = read_fs_surface
rng = np.random.default_rng(20261129)

# --- sphere fit ------------------------------------------------------------------------------------------------
ico3 = _get_ico_surface(3)
u = ico3["rr"]
bumps = 1.0 + 0.02 * np.sin(3.0 * np.arctan2(u[:, 1], u[:, 0])) * (1.0 - u[:, 2] ** 2)
points_mm = (np.array([3.0, -5.0, 40.0]) + 85.0 * np.array([1.0, 1.04, 0.97]) * (u * bumps[:, None]))
points_mm = points_mm.astype(np.float32).astype(float)
write_fs_surface(HERE / "sphere_fit.surf", points_mm, ico3["tris"])
surf = complete_surface_info(dict(rr=points_mm / 1000.0, tris=ico3["tris"].copy(), id=FIFF.FIFFV_BEM_SURF_ID_HEAD,
                                  coord_frame=FIFF.FIFFV_COORD_MRI, np=len(u), ntri=len(ico3["tris"])),
                             copy=False, verbose=False)
mne.write_bem_surfaces(HERE / "sphere_fit-bem.fif", [surf], overwrite=True)
points = points_mm / 1000.0
radius_alg, origin_alg = _fit_sphere(points)
fit = least_squares(lambda c: np.linalg.norm(points - c, axis=1) - np.linalg.norm(points - c, axis=1).mean(),
                    origin_alg, xtol=1e-15, ftol=1e-15, gtol=1e-15)
radius_geo = np.linalg.norm(points - fit.x, axis=1).mean()
with open(HERE / "sphere_fit_reference.txt", "w") as fid:
    fid.write("# geometric: x y z R [m]; algebraic (mne.bem._fit_sphere): x y z R [m]\n")
    fid.write(" ".join(f"{v:.9f}" for v in (*fit.x, radius_geo)) + "\n")
    fid.write(" ".join(f"{v:.9f}" for v in (*origin_alg, radius_alg)) + "\n")

# --- morph maps and labels -------------------------------------------------------------------------------------
subjects_dir = HERE / "subjects"
for subject, grade in (("from", 3), ("to", 4)):
    ico = _get_ico_surface(grade)
    for hemi in ("lh", "rh"):
        rot = Rotation.random(random_state=rng).as_matrix()
        write_fs_surface(subjects_dir / subject / "surf" / f"{hemi}.sphere.reg", 100.0 * ico["rr"] @ rot.T, ico["tris"])
    if subject == "to":
        white = np.array([-35.0, -10.0, 20.0]) + np.array([30.0, 60.0, 45.0]) * ico["rr"]
        write_fs_surface(subjects_dir / subject / "surf" / "lh.white", white.astype(np.float32), ico["tris"])

mmap_1 = mne.morph_map._make_morph_map("from", "to", subjects_dir, False)
mmap_2 = mne.morph_map._make_morph_map("to", "from", subjects_dir, False)
mne.morph_map._write_morph_map(HERE / "from-to-morph.fif", "from", "to", mmap_1, mmap_2)

from_sphere = read_fs_surface(subjects_dir / "from" / "surf" / "lh.sphere.reg")[0]
to_sphere = read_fs_surface(subjects_dir / "to" / "surf" / "lh.sphere.reg")[0]
to_white = read_fs_surface(subjects_dir / "to" / "surf" / "lh.white")[0]
label_vertices = np.sort(rng.choice(len(from_sphere), 40, replace=False))
mne.Label(label_vertices, from_sphere[label_vertices] / 1000.0, hemi="lh", subject="from").save(HERE / "lh.input.label")
morphed = np.unique(cKDTree(to_sphere).query(from_sphere[label_vertices])[1])
mne.Label(morphed, to_white[morphed] / 1000.0, hemi="lh", subject="to").save(HERE / "morphed-lh.label")

# --- volume source space ---------------------------------------------------------------------------------------
ico2 = _get_ico_surface(2)
vol_surfs = []
for id_, radius in ((FIFF.FIFFV_BEM_SURF_ID_HEAD, 0.09), (FIFF.FIFFV_BEM_SURF_ID_BRAIN, 0.07)):
    # The centre is off the 20-mm grid, so no grid point lies exactly VOL_EXCLUDE from it
    rr = (np.array([0.0013, 0.0117, 0.0405]) + radius * np.array([1.0, 1.1, 0.9]) * ico2["rr"]).astype(np.float32)
    vol_surfs.append(complete_surface_info(dict(rr=rr.astype(float), tris=ico2["tris"].copy(), id=id_, sigma=0.3,
                                                coord_frame=FIFF.FIFFV_COORD_MRI, np=len(rr), ntri=len(ico2["tris"])),
                                           copy=False, verbose=False))
mne.write_bem_surfaces(HERE / "vol_bem.fif", vol_surfs, overwrite=True)
mne.write_bem_surfaces(HERE / "vol_inner.fif", [vol_surfs[1]], overwrite=True)
vol_src = mne.setup_volume_source_space(pos=VOL_GRID * 1000.0, bem=HERE / "vol_inner.fif", mindist=VOL_MINDIST * 1000.0,
                                        exclude=VOL_EXCLUDE * 1000.0, add_interpolator=False)
vol_src.save(HERE / "vol-src-reference.fif", overwrite=True)
(HERE / "vol_inner.fif").unlink()

# --- forward solutions -----------------------------------------------------------------------------------------
sample = Path(mne.datasets.sample.data_path(download=False)) / "MEG" / "sample" / "sample_audvis_raw.fif"
info = mne.io.read_info(sample, verbose=False)
picks = list(mne.pick_types(info, meg=True, exclude="bads")[[0, 1, 2, 30, 31, 32, 90, 91, 92, 200, 201, 202]])
picks += list(mne.pick_types(info, meg=False, eeg=True, exclude="bads")[[0, 10, 20, 30, 40, 50]])
info_full = mne.pick_info(info, picks)
info = mne.create_info([ch["ch_name"] for ch in info_full["chs"]], info_full["sfreq"], "misc")
with info._unlock():
    info["chs"] = info_full["chs"]
    info["dev_head_t"] = info_full["dev_head_t"]
info._update_redundant()
info._check_consistency()
mne.io.RawArray(np.zeros((len(picks), 10)), info, verbose=False).save(HERE / "fwd_meas.fif", overwrite=True,
                                                                    verbose=False)
src_rr = np.array([[0.0, 0.0, 0.05], [0.02, 0.01, 0.06], [-0.03, 0.02, 0.04], [0.01, -0.03, 0.07],
                   [0.04, 0.0, 0.03], [-0.02, -0.02, 0.08], [0.0, 0.035, 0.055], [-0.04, 0.0, 0.05]])
src_nn = np.tile([0.0, 0.0, 1.0], (len(src_rr), 1))
src = mne.setup_volume_source_space(pos=dict(rr=src_rr, nn=src_nn), verbose=False)
src.save(HERE / "fwd-src.fif", overwrite=True, verbose=False)
fwds = []
for origin, name in ((FWD_ORIGIN_A, "fwd_a"), (FWD_ORIGIN_B, "fwd_b")):
    sphere = mne.make_sphere_model(r0=origin, head_radius=0.09, verbose=False)
    fwd = mne.make_forward_solution(info, trans=None, src=src, bem=sphere, meg=True, eeg=True, mindist=0.0,
                                    verbose=False)
    mne.write_forward_solution(HERE / f"{name}-fwd.fif", fwd, overwrite=True, verbose=False)
    fwds.append(fwd)
mne.write_forward_solution(HERE / "avg-fwd.fif", mne.average_forward_solutions(fwds, weights=[1.0, 3.0]),
                           overwrite=True, verbose=False)
