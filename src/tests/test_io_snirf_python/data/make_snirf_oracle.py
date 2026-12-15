#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of read_raw_snirf and write_raw_snirf (TASK 29, T29.3).

The SNIRF files of MNE-Python's testing data (SNIRF/, version 0.176): the committed copies of four small ones
(kernel_hb.snirf = Kernel/Flow2/.../c345d04_5.snirf with HbO/HbR, kernel_td_moments.snirf = c345d04_3.snirf
with time-domain moments, mne_nirs_cw.snirf = MNE-NIRS/20220217/20220217_nirx_15_3_recording.snirf,
labnirs_3wl_cw.snirf = Labnirs/labnirs_3wl_raw_recording.snirf with three wavelengths) and, where MNE's testing
data is, all fourteen.

snirf_oracle.json holds what mne.io.read_raw_snirf reads from each: sfreq, the channels (names, kinds, coil
types, units, cal, coordinate frames; loc with midpoint, source, detector, wavelength and time delay or moment
order, as the SHA-256 of loc in float32, the precision of MNE-CPP's channel positions), the digitization points
(the same), the SHA-256 of the data in C order and its first values, annotations and meas_date; and, for the
HDF5 reader, values as h5py reads them. The committed files also list every channel and point in full.

MNE-Python bug (1.13.2, fixed on MNE-Python's main branch): landmarkPos3D is divided by the length scale
instead of multiplied, so the landmarks of files in mm end up 10^6 times too far away. The oracle holds the
landmarks scaled as the optodes ("dig") next to MNE-Python's ("dig_mne_python").

``--verify`` reads the files MNE-CPP wrote (mnecpp_*.snirf, written by test_io_snirf_python when
MNE_CPP_SNIRF_FIXTURE_DIR names this directory, as mne_nirs.io.write_raw_snirf writes) and writes
mnecpp_written_oracle.json. MNE-NIRS 0.7.3 is installed without its dependencies (pandas etc.); its writer is
only described here, MNE-CPP's writer follows mne_nirs/io/snirf/_snirf.py.

Run from this directory with the pinned reference environment:

    python make_snirf_oracle.py            # snirf_oracle.json
    python make_snirf_oracle.py --verify   # mnecpp_written_oracle.json from the files MNE-CPP wrote
"""

import argparse
import hashlib
import json
import sys
from pathlib import Path

import h5py
import mne
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
COMMITTED = ["kernel_hb.snirf", "kernel_td_moments.snirf", "mne_nirs_cw.snirf", "labnirs_3wl_cw.snirf"]


def sha256(array, dtype="<f8"):
    return hashlib.sha256(np.ascontiguousarray(array, dtype=dtype).tobytes()).hexdigest()


def num(x):
    return None if np.isnan(x) else float(x)


def describe(path, full=True):
    raw = mne.io.read_raw_snirf(path, preload=True)
    data = raw.get_data()
    info = raw.info
    out = {
        "sfreq": float(info["sfreq"]), "n_times": int(raw.n_times),
        "chs": [{"name": ch["ch_name"], "kind": int(ch["kind"]), "coil_type": int(ch["coil_type"]),
                 "unit": int(ch["unit"]), "cal": float(ch["cal"]), "coord_frame": int(ch["coord_frame"]),
                 "loc": [num(x) for x in ch["loc"]]} for ch in info["chs"]],
        "dig": [{"kind": int(d["kind"]), "ident": int(d["ident"]), "coord_frame": int(d["coord_frame"]),
                 "r": [num(x) for x in d["r"]]} for d in (info["dig"] or [])],
        "data": {"shape": list(data.shape), "sha256": sha256(data), "first": data[:3, :3].ravel().tolist()},
        "annotations": {"onset": raw.annotations.onset.tolist(), "duration": raw.annotations.duration.tolist(),
                        "description": list(raw.annotations.description)},
        "meas_date": [int(info["meas_date"].timestamp() // 1), int(info["meas_date"].microsecond)],
    }
    with h5py.File(path) as f:
        unit = f["nirs/metaDataTags/LengthUnit"][()]
        unit = (unit[0] if np.ndim(unit) else unit).decode()
        scale = {"m": 1.0, "cm": 1e-2, "mm": 1e-3}[unit]
        if "landmarkPos3D" in f["nirs/probe"] and scale != 1.0:
            out["dig_mne_python"] = [dict(d) for d in out["dig"]]
            for d in out["dig"]:
                d["r"] = [None if x is None else x * scale * scale for x in d["r"]]
        out["hdf5"] = {
            "time_sha256": sha256(f["nirs/data1/time"][()]),
            "series_sha256": sha256(f["nirs/data1/dataTimeSeries"][()]),
            "wavelengths": f["nirs/probe/wavelengths"][()].astype(float).ravel().tolist(),
            "sourcePos3D": f["nirs/probe/sourcePos3D"][()].astype(float).ravel().tolist()
            if "sourcePos3D" in f["nirs/probe"] else None,
            "formatVersion": f["formatVersion"][()].decode() if not np.ndim(f["formatVersion"][()])
            else f["formatVersion"][()][0].decode(),
        }
    out["n_chs"] = len(out["chs"])
    out["n_dig"] = len(out["dig"])
    out["channels_sha256"] = hashlib.sha256("\n".join(
        f"{c['name']}\t{c['kind']}\t{c['coil_type']}\t{c['unit']}\t{c['coord_frame']}" for c in out["chs"]
    ).encode()).hexdigest()
    out["cals"] = sorted({c["cal"] for c in out["chs"]})
    loc = np.array([[np.nan if x is None else x for x in c["loc"]] for c in out["chs"]])
    out["loc_f32_sha256"] = sha256(loc, "<f4")
    dig = np.array([[np.nan if x is None else x for x in d["r"]] for d in out["dig"]]).reshape(-1, 3)
    out["dig_f32_sha256"] = sha256(dig, "<f4")
    out["dig_head"] = hashlib.sha256("\n".join(
        f"{d['kind']}\t{d['ident']}\t{d['coord_frame']}" for d in out["dig"]).encode()).hexdigest()
    if not full:
        if len(out["chs"]) > 4:
            out["chs"] = out["chs"][:2] + out["chs"][-2:]
        if len(out["dig"]) > 6:
            out["dig"] = out["dig"][:4] + out["dig"][-2:]
        out.pop("dig_mne_python", None)
        n = len(out["annotations"]["onset"])
        if n > 20:
            out["annotations"] = {k: v[:10] + v[-10:] for k, v in out["annotations"].items()}
    out["n_annotations"] = len(raw.annotations)
    out["annotations_sha256"] = hashlib.sha256(
        np.ascontiguousarray(raw.annotations.onset, "<f8").tobytes()
        + np.ascontiguousarray(raw.annotations.duration, "<f8").tobytes()
        + "\n".join(raw.annotations.description).encode()).hexdigest()
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--verify", action="store_true", help="read the files MNE-CPP wrote with MNE-Python")
    args = parser.parse_args()
    if args.verify:
        files = sorted(HERE.glob("mnecpp_*.snirf"))
        if not files:
            sys.exit("no mnecpp_*.snirf here: run test_io_snirf_python with MNE_CPP_SNIRF_FIXTURE_DIR set first")
        oracle = {"generator": "make_snirf_oracle.py --verify", "mne": mne.__version__,
                  "files": {p.name: describe(p) for p in files}}
        (HERE / "mnecpp_written_oracle.json").write_text(json.dumps(oracle, indent=0) + "\n", encoding="utf-8")
        return
    testing = Path(mne.datasets.testing.data_path(download=False)) / "SNIRF"
    oracle = {"generator": "make_snirf_oracle.py", "mne": mne.__version__,
              "testing_version": (testing.parent / "version.txt").read_text().strip(),
              "committed": {name: describe(HERE / name) for name in COMMITTED},
              "testing": {str(p.relative_to(testing)): describe(p, full=False) for p in sorted(testing.rglob("*.snirf"))}}
    (HERE / "snirf_oracle.json").write_text(json.dumps(oracle, indent=0) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
