#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of MNE Analyze's File contents (test_analyze_core): what MNE-Python reads (the headers of lh.white and T1.mgz by their layout)
from one file of every kind MNE Analyze opens, in mne-cpp-test-data and the MNE sample data.

file_oracle.json maps a file (relative to resources/data) to its kind and the facts the inspector must report the same:
channel counts, sampling rate, samples, conditions and their averages, source counts, vertex and triangle counts,
times, transform translations, digitizer counts, dipoles and volume dimensions.

Run from this directory with the pinned reference environment: python make_file_oracle.py
"""

import csv
import gzip
import json
import struct
import sys
from pathlib import Path

import numpy as np

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402
from mne.label import _read_annot  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
DATA = Path(__file__).resolve().parents[4] / "resources" / "data"
TEST = "mne-cpp-test-data"
SAMPLE = "MNE-sample-data"


def number(v):
    return float(f"{float(v):.9g}")


oracle = {}

raw = mne.io.read_raw_fif(DATA / TEST / "MEG/sample/sample_audvis_trunc_raw.fif")
kinds = {}
for d in raw.info["dig"]:
    kinds[int(d["kind"])] = kinds.get(int(d["kind"]), 0) + 1
oracle[f"{TEST}/MEG/sample/sample_audvis_trunc_raw.fif"] = {
    "kind": "raw", "nchan": raw.info["nchan"], "sfreq": number(raw.info["sfreq"]), "n_times": raw.n_times,
    "first_samp": raw.first_samp, "dig": len(raw.info["dig"]), "bads": len(raw.info["bads"]),
    "dig_cardinal": kinds.get(1, 0), "dig_hpi": kinds.get(2, 0), "dig_eeg": kinds.get(3, 0), "dig_extra": kinds.get(4, 0)}

evokeds = mne.read_evokeds(DATA / TEST / "MEG/sample/sample_audvis-ave.fif")
oracle[f"{TEST}/MEG/sample/sample_audvis-ave.fif"] = {
    "kind": "evoked", "nchan": evokeds[0].info["nchan"], "conditions": [e.comment for e in evokeds], "nave": [e.nave for e in evokeds],
    "tmin_ms": number(evokeds[0].times[0] * 1000.0), "tmax_ms": number(evokeds[0].times[-1] * 1000.0)}

cov = mne.read_cov(DATA / TEST / "MEG/sample/sample_audvis-cov.fif")
oracle[f"{TEST}/MEG/sample/sample_audvis-cov.fif"] = {"kind": "covariance", "nchan": len(cov.ch_names), "nfree": int(cov["nfree"])}

fwd = mne.read_forward_solution(DATA / TEST / "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif")
oracle[f"{TEST}/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif"] = {"kind": "forward", "nsource": int(fwd["nsource"]), "nchan": int(fwd["nchan"])}

inv = mne.minimum_norm.read_inverse_operator(DATA / SAMPLE / "MEG/sample/sample_audvis-meg-oct-6-meg-inv.fif")
# How it was made: the loose prior of the tangential orientations, the depth weights, the rank of the whitened gain
# (its non-zero singular values), the noise covariance's rank (non-zero eigenvalues) and the projectors
loose = sorted({round(float(v), 4) for v in inv["orient_prior"]["data"]} - {1.0})
oracle[f"{SAMPLE}/MEG/sample/sample_audvis-meg-oct-6-meg-inv.fif"] = {
    "kind": "inverse", "nsource": int(inv["nsource"]), "nchan": int(inv["nchan"]),
    "loose": loose[0] if loose else 1.0,
    "depth": [float(inv["depth_prior"]["data"].min()), float(inv["depth_prior"]["data"].max())],
    "rank": int((inv["sing"] > 0).sum()), "noise_rank": int((inv["noise_cov"]["eig"] > 0).sum()),
    "projs": [p["desc"] for p in inv["projs"]]}

src = mne.read_source_spaces(DATA / TEST / "subjects/sample/bem/sample-oct-6-src.fif")
oracle[f"{TEST}/subjects/sample/bem/sample-oct-6-src.fif"] = {"kind": "source_space", "nuse": [int(s["nuse"]) for s in src], "np": [int(s["np"]) for s in src]}

stc = mne.read_source_estimate(DATA / TEST / "Result/parity/compute_raw_inverse/ref-lh.stc")
oracle[f"{TEST}/Result/parity/compute_raw_inverse/ref-lh.stc"] = {
    "kind": "source_estimate", "lh_vertices": len(stc.vertices[0]), "rh_vertices": len(stc.vertices[1]), "n_times": len(stc.times),
    "tmin_ms": number(stc.tmin * 1000.0), "tstep_ms": number(stc.tstep * 1000.0)}

# The header of a FreeSurfer triangle file: magic 0xFFFFFE, two lines of text, vertex and triangle counts
blob = (DATA / TEST / "subjects/sample/surf/lh.white").read_bytes()
assert blob[:3] == b"\xff\xff\xfe"
start = blob.index(b"\n\n", 3) + 2
nvert, ntri = struct.unpack(">2i", blob[start:start + 8])
oracle[f"{TEST}/subjects/sample/surf/lh.white"] = {"kind": "surface", "vertices": nvert, "triangles": ntri}

labels, ctab, names = _read_annot(DATA / TEST / "subjects/sample/label/lh.aparc.annot")
oracle[f"{TEST}/subjects/sample/label/lh.aparc.annot"] = {"kind": "annotation", "vertices": len(labels), "labels": len(names)}

label = mne.read_label(DATA / TEST / "subjects/sample/label/lh.V1.label")
oracle[f"{TEST}/subjects/sample/label/lh.V1.label"] = {"kind": "label", "vertices": len(label.vertices)}

for name, kind in (("sample-5120-bem.fif", "bem"), ("sample-5120-bem-sol.fif", "bem_solution"), ("sample-1280-1280-1280-bem.fif", "bem")):
    surfs = mne.read_bem_surfaces(DATA / TEST / f"subjects/sample/bem/{name}")
    oracle[f"{TEST}/subjects/sample/bem/{name}"] = {"kind": kind, "np": [int(s["np"]) for s in surfs], "ntri": [int(s["ntri"]) for s in surfs],
                                                    "sigma": [float(s["sigma"]) for s in surfs]}

trans = mne.read_trans(DATA / SAMPLE / "MEG/sample/sample_audvis_raw-trans.fif")
oracle[f"{SAMPLE}/MEG/sample/sample_audvis_raw-trans.fif"] = {
    "kind": "transform", "from": int(trans["from"]), "to": int(trans["to"]), "translation_mm": [number(t * 1000.0) for t in trans["trans"][:3, 3]]}

dip = mne.read_dipole(DATA / SAMPLE / "MEG/sample/sample_audvis_set1.dip")
oracle[f"{SAMPLE}/MEG/sample/sample_audvis_set1.dip"] = {"kind": "dipoles", "count": len(dip.times), "first_ms": number(dip.times[0] * 1000.0),
                                                        "best_gof": number(np.max(dip.gof))}
# The same dipoles in xfit's binary format, written and read back by MNE-Python (sample_audvis_set1.bdip next to this file)
# (with zero confidence limits: the .dip file has none, and Dipole.save() of MNE-Python 1.11 needs them as arrays)
zeros = {key: np.zeros(len(dip.times)) for key in ("depth", "long", "trans", "qlong", "qtrans", "vol")}
mne.Dipole(dip.times, dip.pos, dip.amplitude, dip.ori, dip.gof, conf=zeros, khi2=dip.khi2).save(HERE / "sample_audvis_set1.bdip", overwrite=True)
bdip = mne.read_dipole(HERE / "sample_audvis_set1.bdip")
oracle["sample_audvis_set1.bdip"] = {"kind": "dipoles", "count": len(bdip.times), "first_ms": number(bdip.times[0] * 1000.0),
                                     "best_gof": number(np.max(bdip.gof)), "first_pos_mm": [number(v * 1000.0) for v in bdip.pos[0]],
                                     "first_amplitude_nam": number(bdip.amplitude[0] * 1e9), "first_khi2": number(bdip.khi2[0])}

# The MGH header (FreeSurfer's mghformat): version, width, height, depth, frames, type, dof, RAS flag, voxel sizes,
# direction cosines and c_ras - scanner RAS minus surface RAS
with gzip.open(DATA / SAMPLE / "subjects/sample/mri/T1.mgz", "rb") as f:
    header = f.read(284)
dims = struct.unpack(">4i", header[4:20])
zooms = struct.unpack(">3f", header[30:42])
c_ras = struct.unpack(">3f", header[78:90])
oracle[f"{SAMPLE}/subjects/sample/mri/T1.mgz"] = {"kind": "mri", "shape": list(dims[:3]), "frames": dims[3], "zooms": [number(z) for z in zooms],
                                                  "c_ras_mm": [number(c) for c in c_ras]}

with open(DATA / TEST / "BIDS/sub-01/ses-01/ieeg/sub-01_ses-01_electrodes.tsv", newline="", encoding="utf-8") as f:
    rows = [r for r in csv.DictReader(f, delimiter="\t") if r.get("x", "n/a") != "n/a"]
oracle[f"{TEST}/BIDS/sub-01/ses-01/ieeg/sub-01_ses-01_electrodes.tsv"] = {"kind": "electrodes", "contacts": len(rows)}

(HERE / "file_oracle.json").write_text(json.dumps(oracle, indent=2, default=int) + "\n", encoding="utf-8")
print(json.dumps(oracle, indent=1, default=int)[:4000])
