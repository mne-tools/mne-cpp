#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Read a recording of MNE Scan made after its Digitize step with MNE-Python and compare it with the digitization saved
beside it and with the head that was digitized (T25.3, D59).

Usage: check_scan_digitization.py spec.json

spec.json names the recording ("recording"), the -dig.fif saved beside it ("dig"), the device to head transform the
session took from its HPI fit ("dev_head_t", 16 numbers, row major) and the recording the simulated digitizer touched
("head"). mne.io.read_raw_fif(recording).info["dig"] must equal mne.channels.read_dig_fif(dig) point by point (kind,
ident, head frame, position within 1 um), and the points of the head of the same kind and ident (the simulated stylus
touched them); info["dev_head_t"] must go from the MEG device to the head and equal the fit within 1e-6. Prints the
distance of the fitted head position from the one of the head's own measurement info, then OK, or the first mismatch
and exits 1. Exits 2 when MNE-Python is missing, so the test can skip. Every warning is an error.
"""

import json
import sys
import warnings
from pathlib import Path

try:
    import numpy as np

    import mne
    from mne.io.constants import FIFF
except ImportError as exc:  # pragma: no cover - environment dependent
    print(f"SKIP {exc}")
    sys.exit(2)

TOLERANCE_M = 1e-6


def fail(message):
    print(f"FAIL {message}")
    sys.exit(1)


def close(got, want, what, tolerance=TOLERANCE_M):
    got = np.asarray(got, dtype=float)
    want = np.asarray(want, dtype=float)
    if got.shape != want.shape or not np.all(np.abs(got - want) <= tolerance):
        fail(f"{what}: {got.tolist()} instead of {want.tolist()}")


def main():
    spec = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))
    warnings.simplefilter("error")
    mne.set_log_level("ERROR")
    info = mne.io.read_raw_fif(spec["recording"]).info
    saved = mne.channels.read_dig_fif(spec["dig"]).dig
    recorded = info["dig"]
    if len(recorded) != len(saved):
        fail(f"the recording holds {len(recorded)} points, the -dig.fif {len(saved)}")
    head = {(int(d["kind"]), int(d["ident"])): d["r"] for d in mne.io.read_raw_fif(spec["head"]).info["dig"]}
    for got, want in zip(recorded, saved):
        key = (int(got["kind"]), int(got["ident"]))
        if key != (int(want["kind"]), int(want["ident"])):
            fail(f"point {key} where the -dig.fif has {(int(want['kind']), int(want['ident']))}")
        if int(got["coord_frame"]) != FIFF.FIFFV_COORD_HEAD or int(want["coord_frame"]) != FIFF.FIFFV_COORD_HEAD:
            fail(f"point {key} is not in head coordinates")
        close(got["r"], want["r"], f"point {key} of the recording against the -dig.fif")
        if key not in head:
            fail(f"point {key} is not a point of the head digitized")
        close(got["r"], head[key], f"point {key} against the head digitized")
    transform = info["dev_head_t"]
    if transform["from"] != FIFF.FIFFV_COORD_DEVICE or transform["to"] != FIFF.FIFFV_COORD_HEAD:
        fail(f"dev_head_t goes from {transform['from']} to {transform['to']}")
    close(transform["trans"], np.reshape(spec["dev_head_t"], (4, 4)), "dev_head_t against the HPI fit")
    own = mne.io.read_raw_fif(spec["head"]).info["dev_head_t"]["trans"]
    moved = np.linalg.norm(transform["trans"][:3, 3] - own[:3, 3]) * 1000.0
    cosine = (np.trace(transform["trans"][:3, :3] @ own[:3, :3].T) - 1.0) / 2.0
    turned = np.degrees(np.arccos(np.clip(cosine, -1.0, 1.0)))
    print(f"HPI fit {moved:.2f} mm and {turned:.2f} deg from the head position of {Path(spec['head']).name}")
    print("OK")


if __name__ == "__main__":
    main()
