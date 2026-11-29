#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the oracle of the mne_smooth test of test_tool_inverse_operator.

mne_smooth replaces, in each of --smooth steps, the value of every vertex by the mean of its neighbours on the
triangulation (S(i, j) = 1 / deg(i) for each neighbour j, an isolated vertex keeps its value). The triangulation is
that of the left hemisphere of mne-cpp-test-data/subjects/sample/bem/sample-oct-6-src.fif as MNE-Python reads it,
which is the triangulation of subjects/sample/surf/lh.white (checked here by reading the FreeSurfer file directly).

smooth_input.txt is the input of the tool: "vertex value" lines, a comment, an empty line, a line with a value only
(the vertex is the number of values read before it) and a vertex outside the surface, which the tool ignores.
smooth_oracle.json holds the non-zero values after two steps, as scipy.sparse computes them.

Run from this directory with the pinned reference environment: python make_smooth_oracle.py
"""

import json
import sys
from pathlib import Path

import numpy as np
from scipy import sparse

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
DATA = Path(__file__).resolve().parents[4] / "resources" / "data" / "mne-cpp-test-data"
STEPS = 2


def read_freesurfer_tris(path):
    """The triangles of a FreeSurfer triangle surface file."""
    with open(path, "rb") as f:
        assert f.read(3) == b"\xff\xff\xfe"
        f.readline()
        f.readline()
        nvert, ntri = np.frombuffer(f.read(8), ">i4")
        f.seek(nvert * 12, 1)
        return np.frombuffer(f.read(ntri * 12), ">i4").reshape(ntri, 3)


src = mne.read_source_spaces(DATA / "subjects/sample/bem/sample-oct-6-src.fif")
tris = src[0]["tris"]
nvert = src[0]["np"]
assert np.array_equal(tris, read_freesurfer_tris(DATA / "subjects/sample/surf/lh.white"))

edges = np.concatenate([tris[:, [0, 1]], tris[:, [1, 2]], tris[:, [2, 0]]])
edges = np.concatenate([edges, edges[:, ::-1]])
adjacency = sparse.coo_matrix((np.ones(len(edges)), (edges[:, 0], edges[:, 1])), shape=(nvert, nvert)).tocsr()
adjacency.data[:] = 1.0  # each neighbour once
degree = np.asarray(adjacency.sum(axis=1)).ravel()
smoother = sparse.diags(1.0 / degree) @ adjacency

inputs = {1000: 1.0, 50000: -2.0, 120000: 0.5}
lines = ["# vertex value", "1000 1.0", "", "50000 -2.0", "120000 0.5", "4.0", f"{nvert + 10} 9.0"]
inputs[3] = 4.0  # "4.0" alone is the fourth value read, so it belongs to vertex 3
(HERE / "smooth_input.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")

values = np.zeros(nvert)
for vertex, value in inputs.items():
    values[vertex] = value
for _ in range(STEPS):
    values = smoother @ values

nonzero = np.nonzero(values)[0]
oracle = {
    "generated_with": f"mne {mne.__version__}, numpy {np.__version__}",
    "steps": STEPS,
    "nvert": int(nvert),
    "vertices": [int(v) for v in nonzero],
    "values": [float(f"{values[v]:.12g}") for v in nonzero],
}
(HERE / "smooth_oracle.json").write_text(json.dumps(oracle, separators=(",", ":")) + "\n", encoding="utf-8")
print("wrote", HERE / "smooth_oracle.json", len(nonzero), "values")
