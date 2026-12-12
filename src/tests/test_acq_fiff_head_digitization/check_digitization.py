#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Read what a HeadDigitization of test_acq_fiff_head_digitization wrote with MNE-Python and compare it with the
oracle (data/digitize_oracle.json, written by data/make_digitize_oracle.py with MNE-Python and MNE-BIDS).

Usage: check_digitization.py spec.json

spec.json names the oracle, the -dig.fif, and the BIDS folders of the EEG and the MEG digitization. The -dig.fif must
read with mne.channels.read_dig_fif as the oracle's points (kind, ident, head frame, position within 1 um); the head
shape of the MEG digitization must read with MNE-Python's reader of CTF .pos files (mne.io.ctf.eeg._read_pos) as the
oracle's head shape points; the electrodes and coordinate systems must hold the values MNE-BIDS writes. Every warning
is an error. Prints OK, or the first mismatch and exits 1. Exits 2 when MNE-Python is missing, so the test can skip.
"""

import csv
import json
import sys
import warnings
from pathlib import Path

try:
    import numpy as np

    import mne
    from mne.io.ctf.eeg import _read_pos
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


def check_fif(path, oracle):
    montage = mne.channels.read_dig_fif(path)
    want = oracle["sample"]["points"]
    if len(montage.dig) != len(want):
        fail(f"{path} holds {len(montage.dig)} points, MNE-Python read {len(want)} of the sample")
    for got, row in zip(montage.dig, want):
        if [int(got["kind"]), int(got["ident"])] != row[:2]:
            fail(f"point kind {int(got['kind'])} ident {int(got['ident'])} where the sample has {row[:2]}")
        if int(got["coord_frame"]) != mne.io.constants.FIFF.FIFFV_COORD_HEAD:
            fail(f"point {row[:2]} is not in head coordinates")
        close(got["r"], row[2:], f"point {row[:2]}")
    if montage.ch_names != oracle["sample"]["ch_names"]:
        fail(f"the electrodes are {montage.ch_names[:3]}..., the sample's {oracle['sample']['ch_names'][:3]}...")


def read_tsv(path):
    with open(path, encoding="utf-8-sig", newline="") as handle:
        return {row["name"]: row for row in csv.DictReader(handle, delimiter="\t")}


def check_coordinates(got, want, what):
    for key, value in want.items():
        if key not in got:
            fail(f"{what} has no {key}")
        close(got[key], value, f"{what}/{key}")


def check_eeg(folder, oracle):
    want = oracle["bids_eeg"]
    rows = read_tsv(Path(folder) / want["electrodes_file"])
    lines = want["electrodes_tsv"]
    header = lines[0].lstrip("\ufeff").split("\t")
    for line in lines[1:]:
        values = dict(zip(header, line.split("\t")))
        name = values["name"]
        if name not in rows:
            fail(f"{want['electrodes_file']} has no electrode {name}")
        close([float(rows[name][c]) for c in "xyz"], [float(values[c]) for c in "xyz"], f"electrode {name}")
    system = json.loads((Path(folder) / want["coordsystem_file"]).read_text(encoding="utf-8"))
    for key, value in want["coordsystem"].items():
        if key == "AnatomicalLandmarkCoordinates":
            check_coordinates(system[key], value, key)
        elif system.get(key) != value:
            fail(f"{key} is {system.get(key)!r}, MNE-BIDS writes {value!r}")


def check_meg(folder, oracle):
    want = oracle["bids_meg"]
    system = json.loads((Path(folder) / want["coordsystem_file"]).read_text(encoding="utf-8"))
    for key, value in want["coordsystem"].items():
        if key == "HeadCoilCoordinates":
            check_coordinates(system[key], {k: v for k, v in value.items() if k.startswith("coil")}, key)
        elif key == "AnatomicalLandmarkCoordinates":
            check_coordinates(system[key], {k: v for k, v in value.items() if k in ("NAS", "LPA", "RPA")}, key)
        elif system.get(key) != value:
            fail(f"{key} is {system.get(key)!r}, MNE-BIDS writes {value!r}")
    shape = _read_pos(str(folder), {"t_ctf_head_head": mne.transforms.Transform("ctf_head", "head")})
    extras = [row for row in oracle["sample"]["points"] if row[0] == mne.io.constants.FIFF.FIFFV_POINT_EXTRA]
    if len(shape) != len(extras):
        fail(f"the head shape holds {len(shape)} points, the sample {len(extras)}")
    for got, row in zip(shape, extras):
        if int(got["ident"]) != row[1] + 1000:
            fail(f"head shape point {int(got['ident']) - 1000} where the sample has {row[1]}")
        close(got["r"], row[2:], f"head shape point {row[1]}")


def main():
    spec = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))
    warnings.simplefilter("error")
    mne.set_log_level("ERROR")
    oracle = json.loads(Path(spec["oracle"]).read_text(encoding="utf-8"))
    check_fif(spec["fif"], oracle)
    check_eeg(spec["eeg"], oracle)
    check_meg(spec["meg"], oracle)
    print("OK")


if __name__ == "__main__":
    main()
