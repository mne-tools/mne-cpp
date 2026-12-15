#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of read_source_morph and write_source_morph (TASK 29, T29.2).

- surface-morph.h5: mne.compute_source_morph of the dSPM of the sample data's left auditory response
  (sample-stc.h5, three samples at its peak) from "sample" to "fsaverage", spacing=3;
- volume-morph.h5: a volume morph of a 15 mm grid of the sample subject's brain to "fsaverage" (zooms=15 mm,
  one affine and one SDR iteration), saved with its matrix (morph.compute_vol_morph_mat()); dipy's warps and the
  interpolator of the source grid are left out of the file (the matrix holds them; they would make it 170 MB),
  and volume-stc.h5 an estimate on that grid that peaks at the source nearest the auditory peak of the sample
  data (the left superior temporal gyrus).

morph_oracle.json holds what mne.read_source_morph reads (kind, subjects, vertices, the morph matrix by SHA-256
of its dense C-order values, spacing, smooth, zooms) and MNE-Python's morph.apply of the estimates: the values,
and where the peak lands (vertex, hemisphere, aparc label and position on fsaverage's white surface for the
surface morph; vertex, voxel, position in fsaverage's MRI and its aparc+aseg label for the volume morph, from the
NIfTI image morph.apply(..., output="nifti1") gives).

``--verify`` reads the morphs MNE-CPP wrote (mnecpp_*-morph.h5, written by test_inv_source_morph_io_python when
MNE_CPP_MORPH_FIXTURE_DIR names this directory) with read_source_morph, applies them as above and writes
mnecpp_written_oracle.json.

Run from this directory with the pinned reference environment (with dipy) and the MNE sample data:

    python make_morph_oracle.py            # the morphs, estimates and morph_oracle.json
    python make_morph_oracle.py --verify   # mnecpp_written_oracle.json from the files MNE-CPP wrote
"""

import argparse
import hashlib
import json
import sys
from pathlib import Path

import mne
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent


def sample_paths():
    sample = Path(mne.datasets.sample.data_path(download=False))
    return sample / "MEG" / "sample", sample / "subjects"


def matrix_entry(morph):
    mats = []
    if morph.morph_mat is not None:
        mats.append(morph.morph_mat)
    if morph.vol_morph_mat is not None:
        mats.append(morph.vol_morph_mat)
    out = []
    for m in mats:
        dense = np.asarray(m.todense(), dtype="<f8")
        out.append({"shape": list(dense.shape), "nnz": int(m.nnz),
                    "sha256": hashlib.sha256(np.ascontiguousarray(dense).tobytes()).hexdigest()})
    return out


def surface_peak(stc, subjects_dir):
    data = np.abs(stc.data)
    row, time_index = np.unravel_index(np.argmax(data), data.shape)
    hemi = 0 if row < len(stc.vertices[0]) else 1
    vertex = int(np.concatenate(stc.vertices)[row])
    label = next(lab.name for lab in mne.read_labels_from_annot(stc.subject, "aparc", hemi=("lh", "rh")[hemi],
                                                                subjects_dir=subjects_dir) if vertex in lab.vertices)
    rr, _ = mne.read_surface(subjects_dir / stc.subject / "surf" / f"{('lh', 'rh')[hemi]}.white")
    return {"row": int(row), "vertex": vertex, "hemi": hemi, "time_index": int(time_index),
            "value": float(stc.data[row, time_index]), "label": label, "position_mm": [float(x) for x in rr[vertex]]}


def volume_peak(morph, stc_from, stc):
    data = np.abs(stc.data)
    row, time_index = np.unravel_index(np.argmax(data), data.shape)
    vertex = int(stc.vertices[0][row])
    img = morph.apply(stc_from, output="nifti1")
    vol = np.abs(np.asarray(img.dataobj))[..., time_index]
    voxel = np.unravel_index(np.argmax(vol), vol.shape)
    assert tuple(voxel) == np.unravel_index(vertex, morph.shape, order="F")  # vertices count x fastest
    position = img.affine @ np.array([*voxel, 1.0])
    return {"row": int(row), "vertex": vertex, "time_index": int(time_index), "value": float(stc.data[row, time_index]),
            "voxel": [int(v) for v in voxel], "position_mm": [float(x) for x in position[:3]],
            "aparc_aseg": aparc_aseg_label(position[:3])}


def aparc_aseg_label(position):
    """The label of fsaverage's aparc+aseg at a position in its MRI (scanner RAS, mm)."""
    import nibabel as nib

    _, subjects_dir = sample_paths()
    img = nib.load(subjects_dir / "fsaverage" / "mri" / "aparc+aseg.mgz")
    ijk = np.round(np.linalg.inv(img.affine) @ np.array([*position, 1.0])).astype(int)[:3]
    value = int(np.asarray(img.dataobj)[tuple(ijk)])
    lut, _ = mne.read_freesurfer_lut()
    return next(name for name, v in lut.items() if v == value)


def describe(morph, stc_from, subjects_dir):
    out = {"kind": morph.kind, "subject_from": morph.subject_from, "subject_to": morph.subject_to,
           "vertices_to": [int(v) for v in np.concatenate(morph.vertices_to)],
           "space_sizes_to": [len(v) for v in morph.vertices_to], "matrices": matrix_entry(morph),
           "spacing": morph.spacing if isinstance(morph.spacing, int) else None,
           "smooth": morph.smooth if isinstance(morph.smooth, int) else None, "xhemi": bool(morph.xhemi)}
    if morph.kind == "surface":
        out["vertices_from"] = [int(v) for v in np.concatenate(morph.src_data["vertices_from"])]
        out["space_sizes_from"] = [len(v) for v in morph.src_data["vertices_from"]]
    else:
        inuse = morph.src_data["inuse"]
        out["vertices_from"] = [int(v) for i in inuse for v in np.where(i)[0]]
        out["space_sizes_from"] = [int(np.sum(i)) for i in inuse]
        out["points_from"] = [len(i) for i in inuse]
        out["shape"] = [int(s) for s in morph.shape]
        out["affine"] = np.asarray(morph.affine).ravel().tolist()
        out["zooms"] = [float(z) for z in morph.zooms]
    stc = morph.apply(stc_from)
    out["applied"] = {"shape": list(stc.data.shape), "data": stc.data.ravel().tolist(), "subject": stc.subject,
                      "peak": surface_peak(stc, subjects_dir) if morph.kind == "surface" else
                      volume_peak(morph, stc_from, stc)}
    return out


def make_files():
    meg, subjects_dir = sample_paths()
    evoked = mne.read_evokeds(meg / "sample_audvis-ave.fif", condition="Left Auditory", baseline=(None, 0))
    inv = mne.minimum_norm.read_inverse_operator(meg / "sample_audvis-meg-oct-6-meg-inv.fif")
    stc = mne.minimum_norm.apply_inverse(evoked.copy().crop(0.098, 0.102), inv, 1.0 / 9.0, "dSPM")
    stc.save(HERE / "sample-stc.h5", ftype="h5", overwrite=True)
    mne.compute_source_morph(stc, "sample", "fsaverage", subjects_dir=subjects_dir, spacing=3).save(
        HERE / "surface-morph.h5", overwrite=True)

    src = mne.setup_volume_source_space("sample", pos=15.0, surface=subjects_dir / "sample" / "bem" / "inner_skull.surf",
                                        subjects_dir=subjects_dir, mri="T1.mgz")
    morph = mne.compute_source_morph(src, "sample", "fsaverage", subjects_dir=subjects_dir, niter_affine=(1,),
                                     niter_sdr=(1,), zooms=15)
    morph.compute_vol_morph_mat()
    morph.pre_affine = None
    morph.sdr_morph = None
    morph.src_data["interpolator"] = None
    morph.save(HERE / "volume-morph.h5", overwrite=True)
    # A response at the source nearest the auditory peak of the sample data's dSPM (vertex 70819 of the left
    # superior temporal gyrus, MRI surface RAS -42.7, -20.7, 29.9 mm; test_inv_source_estimate_h5_python)
    vertices = src[0]["vertno"]
    target = mne.read_surface(subjects_dir / "sample" / "surf" / "lh.white")[0][70819] / 1000.0
    peak = int(np.argmin(np.linalg.norm(src[0]["rr"][vertices] - target, axis=1)))
    rng = np.random.default_rng(29)
    data = 0.05 * rng.standard_normal((len(vertices), 2))
    data[peak] = [1.0, 0.5]
    mne.VolSourceEstimate(data, [vertices], tmin=0.1, tstep=0.01, subject="sample").save(
        HERE / "volume-stc.h5", ftype="h5", overwrite=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--verify", action="store_true", help="read the morphs MNE-CPP wrote with MNE-Python")
    args = parser.parse_args()
    _, subjects_dir = sample_paths()
    stcs = {"surface": mne.read_source_estimate(HERE / "sample-stc.h5") if (HERE / "sample-stc.h5").exists() else None,
            "volume": mne.read_source_estimate(HERE / "volume-stc.h5") if (HERE / "volume-stc.h5").exists() else None}
    if args.verify:
        files = sorted(HERE.glob("mnecpp_*-morph.h5"))
        if not files:
            sys.exit("no mnecpp_*-morph.h5 here: run test_inv_source_morph_io_python with MNE_CPP_MORPH_FIXTURE_DIR set")
        out = {}
        for path in files:
            morph = mne.read_source_morph(path)
            out[path.name] = describe(morph, stcs[morph.kind], subjects_dir)
        oracle = {"generator": "make_morph_oracle.py --verify", "mne": mne.__version__, "morphs": out}
        (HERE / "mnecpp_written_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")
        return
    make_files()
    stcs = {"surface": mne.read_source_estimate(HERE / "sample-stc.h5"),
            "volume": mne.read_source_estimate(HERE / "volume-stc.h5")}
    oracle = {"generator": "make_morph_oracle.py", "mne": mne.__version__, "morphs": {}}
    for name in ("surface-morph.h5", "volume-morph.h5"):
        morph = mne.read_source_morph(HERE / name)
        oracle["morphs"][name] = describe(morph, stcs[morph.kind], subjects_dir)
    (HERE / "morph_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
