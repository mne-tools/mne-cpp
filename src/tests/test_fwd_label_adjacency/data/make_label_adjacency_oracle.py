#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of mne.label_adjacency and mne.volume_label_adjacency on the MNE sample subject.

Cortical labels: the aparc and aparc.a2009s parcellations of sample (mne.read_labels_from_annot, sorted by name) on
the oct-6 source space sample-oct-6-src.fif. Volume labels: the 7 mm volume source space volume-7mm-src.fif with
aparc+aseg.mgz (aseg="auto"), with aseg.mgz and with six named labels of aparc+aseg.

label_adjacency_oracle.json holds per case the label names (in the order of the rows) and the adjacent pairs (i <= j)
of the matrix, and for the volume cases the number of sources of each label (sources whose nearest atlas voxel has
the label).

Run from this directory with the pinned reference environment and the MNE sample data in
resources/data/MNE-sample-data: python make_label_adjacency_oracle.py
"""

import json
import sys
from pathlib import Path

import numpy as np

import mne
from mne.source_estimate import _volume_labels

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
SUBJECTS = Path(__file__).resolve().parents[4] / "resources" / "data" / "MNE-sample-data" / "subjects"
NAMED = ["Left-Hippocampus", "Left-Amygdala", "Left-Cerebral-White-Matter", "Left-Lateral-Ventricle", "ctx-lh-superiortemporal", "Right-Hippocampus"]


def pairs(matrix):
    coo = matrix.tocoo()
    return sorted({(int(min(i, j)), int(max(i, j))) for i, j in zip(coo.row, coo.col)})


def main():
    src = mne.read_source_spaces(SUBJECTS / "sample" / "bem" / "sample-oct-6-src.fif")
    cases = []
    for parc in ("aparc", "aparc.a2009s"):
        labels = mne.read_labels_from_annot("sample", parc, subjects_dir=SUBJECTS)
        adjacency = mne.label_adjacency(labels, src)
        assert (adjacency != adjacency.T).nnz == 0
        cases.append(dict(kind="surface", parcellation=parc, labels=[label.name for label in labels], pairs=pairs(adjacency)))

    vol = mne.read_source_spaces(SUBJECTS / "sample" / "bem" / "volume-7mm-src.fif")
    for aseg, labels in (("auto", None), ("aseg", None), ("aparc+aseg", NAMED)):
        adjacency, names = mne.volume_label_adjacency(vol, "sample", SUBJECTS, aseg=aseg, labels=labels)
        atlas = SUBJECTS / "sample" / "mri" / ("aparc+aseg.mgz" if aseg == "auto" else f"{aseg}.mgz")
        sources = [len(label.vertices) for label in _volume_labels(vol, (atlas, list(names)), mri_resolution=False)]
        cases.append(dict(kind="volume", atlas=atlas.name, requested=labels or [], labels=list(names), sources=sources, pairs=pairs(adjacency)))

    with open(HERE / "label_adjacency_oracle.json", "w") as out:
        json.dump(dict(mne_version=mne.__version__, cases=cases), out)
        out.write("\n")
    for case in cases:
        print(case["kind"], case.get("parcellation", case.get("atlas")), len(case["labels"]), "labels", len(case["pairs"]), "pairs")


if __name__ == "__main__":
    main()
