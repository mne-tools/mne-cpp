#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of read_source_estimate_h5 and write_source_estimate_h5 (TASK 29, T29.2).

Saves source estimates of every kind with MNE-Python (stc.save(fname, ftype="h5")) and writes stc_oracle.json:
what mne.read_source_estimate reads from each (class, src_type, subject, tmin, tstep, the vertices of each source
space, the SHA-256 of the data in C order) and, for the auditory dSPM estimates of the MNE sample data, where
the peak lands: its vertex, hemisphere, time, value, the aparc label that holds it and its position on the white
surface (MRI surface RAS, mm).

- surface-stc.h5: dSPM of "Left Auditory" (MEG, oct-6), 95-102 ms.
- vector-stc.h5: the vector dSPM in the left superior temporal gyrus (aparc), so the right hemisphere is empty.
- volume-stc.h5: dSPM on the vol-7 source space, three samples.
- mixed-stc.h5: a MixedSourceEstimate of two hemispheres and two volumes.
- mixed_unsorted-stc.h5: the same written through h5io with the vertices of each space permuted. MNE-Python
  1.13.2 sorts only the first two source spaces, keeps 5 of the 12 rows and fails ("Number of vertices (12) and
  stc.data.shape[0] (5) must match"); the oracle holds the correct estimate (every space sorted with its rows),
  which is what MNE-CPP reads.

``--verify`` reads the estimates MNE-CPP wrote (mnecpp_*-stc.h5, written by test_inv_source_estimate_h5_python
when MNE_CPP_STC_FIXTURE_DIR names this directory) with mne.read_source_estimate and writes
mnecpp_written_oracle.json.

Run from this directory with the pinned reference environment and the MNE sample data:

    python make_stc_oracle.py            # the estimates and stc_oracle.json
    python make_stc_oracle.py --verify   # mnecpp_written_oracle.json from the files MNE-CPP wrote
"""

import argparse
import hashlib
import json
import sys
from pathlib import Path

import h5io
import mne
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent


def sha256(array, dtype):
    return hashlib.sha256(np.ascontiguousarray(array, dtype=dtype).tobytes()).hexdigest()


def describe(stc):
    vertices = stc.vertices if isinstance(stc.vertices, list) else [stc.vertices]
    out = {
        "class": type(stc).__name__,
        "src_type": stc._src_type,
        "subject": stc.subject,
        "tmin": float(stc.tmin),
        "tstep": float(stc.tstep),
        "shape": list(stc.data.shape),
        "data_sha256": sha256(stc.data, "<f8"),
        "space_sizes": [len(v) for v in vertices],
        "vertices_sha256": sha256(np.concatenate(vertices), "<i8"),
        "data_sum": float(np.sum(stc.data)),
    }
    if sum(len(v) for v in vertices) <= 64:
        out["vertices"] = [int(x) for v in vertices for x in v]
    return out


def white_mm(subjects_dir, hemi, vertex):
    """The position of a vertex on the white surface in mm (MRI surface RAS)."""
    rr, _ = mne.read_surface(Path(subjects_dir) / "sample" / "surf" / f"{('lh', 'rh')[hemi]}.white")
    return [float(x) for x in rr[vertex]]


def peak_of(stc, src, subjects_dir):
    """Where the peak of a scalar surface estimate lands."""
    vertex, time_index = stc.get_peak(mode="abs", vert_as_index=False, time_as_index=True)
    hemi = 0 if vertex in stc.vertices[0] and np.argmax(np.abs(stc.data).max(axis=1)) < len(stc.vertices[0]) else 1
    labels = mne.read_labels_from_annot(stc.subject, "aparc", hemi=("lh", "rh")[hemi], subjects_dir=subjects_dir)
    label = next(lab.name for lab in labels if vertex in lab.vertices)
    row = np.argmax(np.abs(stc.data).max(axis=1))
    return {
        "vertex": int(vertex),
        "hemi": hemi,
        "row": int(row),
        "time_index": int(time_index),
        "time": float(stc.times[time_index]),
        "value": float(stc.data[row, time_index]),
        "label": label,
        "position_mm": white_mm(subjects_dir, hemi, vertex),
        "src_coord_frame": int(src[hemi]["coord_frame"]),
    }


def make_estimates():
    sample = Path(mne.datasets.sample.data_path(download=False))
    meg = sample / "MEG" / "sample"
    subjects_dir = sample / "subjects"
    evoked = mne.read_evokeds(meg / "sample_audvis-ave.fif", condition="Left Auditory", baseline=(None, 0))
    inv = mne.minimum_norm.read_inverse_operator(meg / "sample_audvis-meg-oct-6-meg-inv.fif")
    window = evoked.copy().crop(0.095, 0.102)
    stc = mne.minimum_norm.apply_inverse(window, inv, 1.0 / 9.0, "dSPM")
    vec = mne.minimum_norm.apply_inverse(window, inv, 1.0 / 9.0, "dSPM", pick_ori="vector")
    stg = next(lab for lab in mne.read_labels_from_annot("sample", "aparc", hemi="lh", subjects_dir=subjects_dir)
               if lab.name == "superiortemporal-lh")
    vec = vec.in_label(stg)
    vol_inv = mne.minimum_norm.read_inverse_operator(meg / "sample_audvis-meg-vol-7-meg-inv.fif")
    vol = mne.minimum_norm.apply_inverse(evoked.copy().crop(0.095, 0.098), vol_inv, 1.0 / 9.0, "dSPM")
    rng = np.random.default_rng(29)
    mixed_vertices = [np.array([3, 17, 120]), np.array([5, 9]), np.array([40, 41, 77, 90]), np.array([2, 8, 11])]
    mixed = mne.MixedSourceEstimate(rng.standard_normal((12, 4)), mixed_vertices, tmin=-0.05, tstep=0.01,
                                    subject="sample")
    estimates = {"surface": stc, "vector": vec, "volume": vol, "mixed": mixed}
    for name, estimate in estimates.items():
        estimate.save(HERE / f"{name}-stc.h5", ftype="h5", overwrite=True)

    # The vertices of each space permuted, written as stc.save does
    perm = [np.array([2, 0, 1]), np.array([1, 0]), np.array([3, 1, 0, 2]), np.array([1, 2, 0])]
    rows = np.concatenate([p + off for p, off in zip(perm, np.cumsum([0] + [len(v) for v in mixed_vertices])[:-1])])
    h5io.write_hdf5(HERE / "mixed_unsorted-stc.h5",
                    dict(vertices=[v[p] for v, p in zip(mixed_vertices, perm)], data=mixed.data[rows],
                         tmin=mixed.tmin, tstep=mixed.tstep, subject=mixed.subject, src_type="mixed"),
                    title="mnepython", overwrite=True)

    oracle = {"generator": "make_stc_oracle.py", "mne": mne.__version__, "estimates": {}}
    for name in estimates:
        oracle["estimates"][f"{name}-stc.h5"] = describe(mne.read_source_estimate(HERE / f"{name}-stc.h5"))
    # MNE-Python cannot read the unsorted file (it keeps the rows of the first two spaces only); the oracle is the
    # sorted estimate
    try:
        mne.read_source_estimate(HERE / "mixed_unsorted-stc.h5")
        oracle["mne_python_unsorted_mixed"] = "read"
    except ValueError as err:
        oracle["mne_python_unsorted_mixed"] = str(err)
    oracle["estimates"]["mixed_unsorted-stc.h5"] = describe(mixed)
    surface = mne.read_source_estimate(HERE / "surface-stc.h5")
    oracle["estimates"]["surface-stc.h5"]["peak"] = peak_of(surface, inv["src"], subjects_dir)
    norm = vec.magnitude()
    vertex, time_index = norm.get_peak(mode="abs", vert_as_index=False, time_as_index=True)
    oracle["estimates"]["vector-stc.h5"]["magnitude_peak"] = {
        "vertex": int(vertex), "time_index": int(time_index), "value": float(np.max(norm.data)),
        "position_mm": white_mm(subjects_dir, 0, vertex), "label": "superiortemporal-lh"}
    return oracle


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--verify", action="store_true", help="read the estimates MNE-CPP wrote with MNE-Python")
    args = parser.parse_args()
    if args.verify:
        files = sorted(HERE.glob("mnecpp_*-stc.h5"))
        if not files:
            sys.exit("no mnecpp_*-stc.h5 here: run test_inv_source_estimate_h5_python with MNE_CPP_STC_FIXTURE_DIR set")
        oracle = {"generator": "make_stc_oracle.py --verify", "mne": mne.__version__,
                  "estimates": {path.name: describe(mne.read_source_estimate(path)) for path in files}}
        (HERE / "mnecpp_written_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")
        return
    oracle = make_estimates()
    (HERE / "stc_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
