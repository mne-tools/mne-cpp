#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the input fixtures and the oracle of test_tool_conversion_extended.

Every input is synthetic and written from the format specification its reader implements:

* ``synth.ds``: a CTF dataset in the res4/meg4 layout of MNE-C ``read_res4.c`` (= ``mne/io/ctf/res4.py``) with two
  trials and a MarkerFile.mrk. ``mne.io.read_raw_ctf`` reads it; its data, channel kinds and marker annotations are
  the oracle of mne_ctf2fiff and mne_convert_ctf_markers.
* ``synth.sqd``/``.sns``/``.hpi``: the fixed-offset KIT layout that mne_kit2fiff reads (see its main.cpp). The
  device-to-head transform of the HPI pairs is fitted with ``mne.coreg.fit_matched_points``.
* ``synth.tufts``/``.cal``/``.elp``: the header and calibration layout that mne_tufts2fiff reads.
* ``synth_dig.txt``: CTF digitizer points in cm; ``mne.transforms.get_ras_to_neuromag_trans`` gives the head frame.
* ``*.mgh``/``float.mgz``: FreeSurfer volumes of every voxel type mne_make_cor_set reads (header as in FreeSurfer's
  mghformat). The voxel-to-surface-RAS transform of a COR set is FreeSurfer's vox2ras-tkr of a 256^3 1 mm volume.
* ``lspcov.lsp``/``lspcov-meas-raw.fif``: an MNE-C LISP covariance (``#2A((...))``) and the measurement whose
  channel names it takes; ``lspcov-expected-cov.fif`` is the same matrix written by ``mne.Covariance.save``.

Run from this directory in the pinned reference environment: python make_conversion_fixtures.py
"""

import gzip
import json
import struct
import sys
from pathlib import Path

import numpy as np

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

HERE = Path(__file__).resolve().parent
oracle = {}


def number(v):
    return float(f"{float(v):.12g}")


# ---------------------------------------------------------------------------------------------------------------------
# CTF dataset
# ---------------------------------------------------------------------------------------------------------------------

CTF_NSAMP = 8
CTF_TRIALS = 2
CTF_SFREQ = 600.0
CTF_PRETRIG = 2

# name, sensor type, proper gain, q gain, io gain, coils [(pos cm, normal)]
CTF_CHANNELS = [
    ("MLC11", 5, -2.0e8, 4.0, 2.0, [((-3.0, 4.0, 10.0), (0.0, 0.6, 0.8)), ((-3.0, 6.4, 13.2), (0.0, 0.6, 0.8))]),
    ("MRC11", 5, 1.5e8, 2.0, 1.0, [((3.0, 4.0, 10.0), (0.0, 0.0, 1.0)), ((3.0, 4.0, 15.0), (0.0, 0.0, 1.0))]),
    ("BG1", 0, -1.0e8, 1.0, 1.0, [((0.0, 0.0, 22.0), (0.0, 0.0, 1.0))]),
    ("G11", 1, 2.0e8, 1.0, 1.0, [((1.0, 2.0, 23.0), (0.0, 0.0, 1.0)), ((1.0, 2.0, 28.0), (0.0, 0.0, 1.0))]),
    ("EEG001", 9, 1.0e6, 1.0, 1.0, []),  # no position: MNE needs a .hc file for EEG positions
    ("UPPT001", 11, 1.0, 1.0, 1.0, []),
    ("UADC001", 18, 2.0e5, 1.0, 1.0, []),
]


def fixed(text, size):
    raw = text.encode("latin-1")
    return raw + b"\0" * (size - len(raw))


def ctf_res4():
    out = bytearray()
    out += fixed("MEG42RS", 8)
    out += fixed("mne-cpp", 256) + fixed("synthetic", 256) + fixed("conversion fixture", 256)
    out += struct.pack(">h", 1)  # nave
    out += fixed("10:20:30", 255) + fixed("01/02/2020", 255)
    assert len(out) == 1288
    out += struct.pack(">ih", CTF_NSAMP, len(CTF_CHANNELS))
    out += b"\0" * 2  # align to 8
    out += struct.pack(">ddh", CTF_SFREQ, CTF_NSAMP * CTF_TRIALS / CTF_SFREQ, CTF_TRIALS)
    out += b"\0" * 2  # align to 4
    out += struct.pack(">ihhi", CTF_PRETRIG, CTF_TRIALS, 0, 0)
    out += b"\0" * 10  # primary trigger, 8 secondary triggers, polarity mask
    out += struct.pack(">h", 0)  # trigger mode
    out += struct.pack(">ih", 0, 0)  # accept/reject, run time display
    out += b"\0" * 2
    out += struct.pack(">iii", 0, 0, 0)  # zero head, artifact mode, padding
    out += fixed("run", 32) + fixed("title", 256) + fixed("", 32) + fixed("", 32) + fixed("subj", 32)
    out += fixed("op", 32) + fixed("", 60)
    run_desc = b"synthetic run"
    out += struct.pack(">i", len(run_desc))
    assert len(out) == 1840
    out += b"\0" * 4
    assert len(out) == 1844
    out += run_desc
    out += struct.pack(">h", 1)  # one filter with two parameters
    out += struct.pack(">diih", 40.0, 1, 2, 2) + struct.pack(">2d", 0.5, 0.25)
    for name, *_ in CTF_CHANNELS:
        out += fixed(name, 32)
    for _, kind, proper, qgain, iogain, coils in CTF_CHANNELS:
        rec = struct.pack(">hhi4dhhi", kind, 0, 0, proper, qgain, iogain, 0.0, len(coils), 0, 0)
        for block in range(2):  # coils, head coils
            for k in range(8):
                pos, norm = coils[k] if k < len(coils) else ((0.0, 0.0, 0.0), (0.0, 0.0, 0.0))
                rec += struct.pack(">3dd3ddhihd", *pos, 0.0, *norm, 0.0, 1, 0, 0, 2.0 if k < len(coils) else 0.0)
        assert len(rec) == 1328
        out += rec
    # One first-order gradiometer coefficient (MNE-Python needs at least one compensation record)
    out += struct.pack(">h", 1)
    out += fixed("MLC11", 32) + struct.pack(">iih", 0x47314252, 0, 1)
    out += fixed("BG1", 31) + b"\0" * 31 * 49 + struct.pack(">d", 0.125) + b"\0" * 8 * 49
    return bytes(out)


ctf_raw = np.array([[(c + 1) * 1000 - 37 * s + 11 * t * (c + 2) for s in range(CTF_NSAMP)]
                    for t in range(CTF_TRIALS) for c in range(len(CTF_CHANNELS))], dtype=">i4")
ctf_raw = ctf_raw.reshape(CTF_TRIALS, len(CTF_CHANNELS), CTF_NSAMP)
ctf_raw[:, 5, :] = np.array([0, 0, 1, 1, 0, 4, 4, 0])  # trigger channel

MARKERS = [("stim", 1, [(0, 0.005), (1, 0.0)]), ("resp", 2, [(0, 0.01)])]


def marker_file():
    lines = ["PATH OF DATASET:", "synth.ds", "", "", "NUMBER OF MARKERS:", str(len(MARKERS)), "", ""]
    for name, classid, samples in MARKERS:
        lines += ["CLASSGROUPID:", "3", "NAME:", name, "COMMENT:", "", "COLOR:", "red", "EDITABLE:", "Yes",
                  "CLASSID:", str(classid), "NUMBER OF SAMPLES:", str(len(samples)), "LIST OF SAMPLES:",
                  "TRIAL NUMBER\t\tTIME FROM SYNC POINT (in seconds)"]
        lines += [f"                  {trial:+d}\t\t\t\t{time:+.6g}" for trial, time in samples]
        lines += ["", ""]
    return "\n".join(lines) + "\n"


ds = HERE / "synth.ds"
ds.mkdir(exist_ok=True)
(ds / "synth.res4").write_bytes(ctf_res4())
(ds / "synth.meg4").write_bytes(b"MEG41CP\0" + ctf_raw.tobytes())
(ds / "MarkerFile.mrk").write_text(marker_file())

raw = mne.io.read_raw_ctf(ds, preload=True, verbose="error")
assert raw.first_samp == 0
oracle["ctf"] = {
    "sfreq": number(raw.info["sfreq"]),
    "n_times": int(raw.n_times),
    "ch_names": raw.ch_names,
    "kinds": [int(ch["kind"]) for ch in raw.info["chs"]],
    "coil_types": [int(ch["coil_type"]) & 0xFFFF for ch in raw.info["chs"]],
    "units": [int(ch["unit"]) for ch in raw.info["chs"]],
    "data": [[number(v) for v in row] for row in raw.get_data()],
    # First coil of each channel as written to the res4, in metres in the CTF device frame
    "r0": [[number(v / 100.0) for v in (c[5][0][0] if c[5] else (0.0, 0.0, 0.0))] for c in CTF_CHANNELS],
    "ez": [[number(v) for v in (c[5][0][1] if c[5] else (0.0, 0.0, 0.0))] for c in CTF_CHANNELS],
}
classid = {name: cid for name, cid, _ in MARKERS}
events = sorted((int(round(a["onset"] * raw.info["sfreq"])), classid[a["description"]]) for a in raw.annotations)
oracle["ctf_markers"] = {"events": [list(e) for e in events]}

# ---------------------------------------------------------------------------------------------------------------------
# KIT (the fixed-offset layout of mne_kit2fiff)
# ---------------------------------------------------------------------------------------------------------------------

KIT_NCHAN = 162
KIT_NSAMP = 12
KIT_HEADER = 16384
header = bytearray(KIT_HEADER)
struct.pack_into("<i", header, 16, 4321)
struct.pack_into("<i", header, 128, KIT_NCHAN)
struct.pack_into("<d", header, 136, 500.0)
struct.pack_into("<i", header, 144, KIT_NSAMP)
struct.pack_into("<i", header, 152, 0)  # 0: data starts after the 16384-byte header
kit_data = np.array([[(c * 7 + s * 13) % 2001 - 1000 for c in range(KIT_NCHAN)] for s in range(KIT_NSAMP)], "<i2")
(HERE / "synth.sqd").write_bytes(bytes(header) + kit_data.tobytes())

kit_sensors = {1: (10.0, -20.0, 30.0, 0.0, 0.0, 1.0), 2: (-15.5, 25.0, 40.0, 0.0, 1.0, 0.0),
               161: (1.0, 2.0, 3.0, 1.0, 0.0, 0.0)}
(HERE / "synth.sns").write_text(
    "# index x y z ox oy oz (mm)\n% another comment\n\n"
    + "".join(f"{i} {' '.join(f'{v:g}' for v in vals)}\n" for i, vals in kit_sensors.items())
    + "0 1 1 1 0 0 1\n999 1 1 1 0 0 1\n3 1 2\n")

# Device points (mm) moved rigidly into the head frame
angle = np.deg2rad(20.0)
rot = np.array([[np.cos(angle), -np.sin(angle), 0.0], [np.sin(angle), np.cos(angle), 0.0], [0.0, 0.0, 1.0]])
dev = np.array([[0.0, 0.0, 0.0], [80.0, 0.0, 0.0], [0.0, 70.0, 0.0], [10.0, 20.0, 50.0]])
head = dev @ rot.T + np.array([5.0, -10.0, 40.0])
lines = ["# dev_x dev_y dev_z head_x head_y head_z (mm)"]
lines += [" ".join(f"{v:.6f}" for v in np.concatenate([dev[i], head[i]])) for i in range(2)]
for i in range(2, 4):
    lines += [" ".join(f"{v:.6f}" for v in dev[i]), " ".join(f"{v:.6f}" for v in head[i])]
(HERE / "synth.hpi").write_text("\n".join(lines) + "\n")
kit_trans = mne.coreg.fit_matched_points(dev / 1000.0, head / 1000.0)
oracle["kit"] = {
    "system_id": 4321,
    "sfreq": 500.0,
    "data": kit_data.T.astype(float).tolist(),
    "sensors": {str(i): [number(v / 1000.0) for v in vals[:3]] + [number(v) for v in vals[3:]]
                for i, vals in kit_sensors.items()},
    "dev_head_t": [[number(v) for v in row] for row in kit_trans],
}

# ---------------------------------------------------------------------------------------------------------------------
# Tufts
# ---------------------------------------------------------------------------------------------------------------------

TUFTS_NCHAN = 4
TUFTS_NSAMP = 250
TUFTS_PERIOD_MS = 100  # 10 Hz: the tool writes 10 s (100 sample) buffers, so this needs three
tufts_header = bytearray(512)
struct.pack_into("<hhih", tufts_header, 0, TUFTS_NCHAN, 0, TUFTS_NSAMP, TUFTS_PERIOD_MS)
tufts_data = np.array([[(s * 5 + c * 101) % 600 - 300 for c in range(TUFTS_NCHAN)] for s in range(TUFTS_NSAMP)], "<i2")
(HERE / "synth.tufts").write_bytes(bytes(tufts_header) + tufts_data.tobytes())
tufts_cals = [1.5e-6, 2.0e-6, 0.5e-6, 1.0e-6]
(HERE / "synth.cal").write_text("# calibration (V per unit)\n" + "".join(f"{c:g}\n" for c in tufts_cals[:2])
                                + "not-a-number\n\n" + "".join(f"{c:g}\n" for c in tufts_cals[2:]))
tufts_elp = [("Nz", 0.0, 95.0, 0.0), ("LPA", -75.0, 0.0, 0.0), ("RPA", 75.0, 0.0, 0.0), ("Cz", 0.0, 0.0, 100.0)]
(HERE / "synth.elp").write_text("% electrode positions (mm)\n" + "".join(
    f"{name}\t{x:g}\t{y:g}\t{z:g}\n" for name, x, y, z in tufts_elp) + "short 1 2\n")
oracle["tufts"] = {
    "sfreq": 1000.0 / TUFTS_PERIOD_MS,
    "names": [e[0] for e in tufts_elp],
    "cals": [number(c) for c in tufts_cals],
    "positions": [[number(v / 1000.0) for v in e[1:]] for e in tufts_elp],
    "data": [[number(v * tufts_cals[c]) for v in tufts_data[:, c]] for c in range(TUFTS_NCHAN)],
}

# ---------------------------------------------------------------------------------------------------------------------
# CTF digitizer points
# ---------------------------------------------------------------------------------------------------------------------

dig_cm = np.array([[9.5, 0.5, 0.2], [0.3, 7.2, -0.4], [-0.2, -7.6, 0.1], [4.0, 3.0, 8.0], [-2.0, -1.0, 9.5]])
(HERE / "synth_dig.txt").write_text(
    "# CTF digitizer points: nasion, left, right, extra (cm)\n"
    + "".join(f"{x:g} {y:g} {z:g}\n" for x, y, z in dig_cm[:3]) + "1.0 2.0\nx y z\n\n"
    + "".join(f"{x:g} {y:g} {z:g}\n" for x, y, z in dig_cm[3:]))
dig_m = dig_cm / 100.0
dig_trans = mne.transforms.get_ras_to_neuromag_trans(dig_m[0], dig_m[1], dig_m[2])
dig_head = mne.transforms.apply_trans(dig_trans, dig_m)
oracle["ctf_dig"] = {
    "kinds": [int(mne.io.constants.FIFF.FIFFV_POINT_CARDINAL)] * 3 + [int(mne.io.constants.FIFF.FIFFV_POINT_EXTRA)] * 2,
    "idents": [int(mne.io.constants.FIFF.FIFFV_POINT_NASION), int(mne.io.constants.FIFF.FIFFV_POINT_LPA),
               int(mne.io.constants.FIFF.FIFFV_POINT_RPA), 1, 2],
    "head": [[number(v) for v in p] for p in dig_head],
}

# ---------------------------------------------------------------------------------------------------------------------
# FreeSurfer mgh/mgz volumes
# ---------------------------------------------------------------------------------------------------------------------

MGH_TYPES = {"uchar": (0, ">u1"), "int": (1, ">i4"), "float": (3, ">f4"), "short": (4, ">i2")}
shape = (3, 2, 2)  # width, height, depth
values = {
    "uchar": np.arange(12).reshape(shape, order="F") * 20,
    "int": np.array([-5, 0, 7, 255, 256, 1000, 3, 9, 128, -300, 42, 254]).reshape(shape, order="F"),
    "float": np.array([-1.5, 0.0, 0.9, 100.7, 254.99, 255.0, 300.0, 12.25, 77.5, 1e6, 3.0, 128.4]).reshape(shape, order="F"),
    "short": np.array([-32768, -1, 0, 1, 200, 255, 256, 32767, 17, 99, 250, 251]).reshape(shape, order="F"),
}


def mgh_bytes(kind, vol, version=1, mri_type=None):
    head = struct.pack(">6i", version, *shape, 1, MGH_TYPES[kind][0] if mri_type is None else mri_type)
    head += b"\0" * (284 - len(head))
    return head + vol.astype(MGH_TYPES[kind][1]).ravel(order="F").tobytes()


oracle["mgh"] = {}
for kind, vol in values.items():
    (HERE / f"{kind}.mgh").write_bytes(mgh_bytes(kind, vol))
    clipped = np.clip(vol.astype(float), 0, 255).astype(np.uint8)  # truncation, as the tool's integer conversion
    oracle["mgh"][kind] = {"shape": list(shape),
                           "slices": [clipped[:, :, k].ravel(order="F").tolist() for k in range(shape[2])]}
(HERE / "float.mgz").write_bytes(gzip.compress(mgh_bytes("float", values["float"]), mtime=0))
(HERE / "long.mgh").write_bytes(mgh_bytes("int", values["int"], mri_type=2))  # MRI_LONG: unsupported
(HERE / "version2.mgh").write_bytes(mgh_bytes("uchar", values["uchar"], version=2))
# FreeSurfer vox2ras-tkr of a conformed 256^3 1 mm (COR) volume, in metres
vox2ras_tkr = np.array([[-1.0, 0.0, 0.0, 128.0], [0.0, 0.0, 1.0, -128.0], [0.0, -1.0, 0.0, 128.0], [0, 0, 0, 1000.0]])
oracle["cor"] = {"vox2mri": [[number(v / 1000.0) for v in row] for row in vox2ras_tkr]}

# ---------------------------------------------------------------------------------------------------------------------
# LISP covariance
# ---------------------------------------------------------------------------------------------------------------------

cov_names = ["EEG 001", "EEG 002", "EEG 003"]
cov = np.array([[4.0e-12, 1.0e-12, -0.5e-12], [1.0e-12, 3.0e-12, 0.25e-12], [-0.5e-12, 0.25e-12, 2.0e-12]])
info = mne.create_info(cov_names, 100.0, "eeg")
mne.io.RawArray(np.zeros((3, 10)), info, verbose="error").save(HERE / "lspcov-meas-raw.fif", overwrite=True,
                                                               verbose="error")
(HERE / "lspcov.lsp").write_text(
    "; sensor covariance\n#2A(" + "\n    ".join("(" + " ".join(f"{v:.6e}" for v in row) + ")" for row in cov) + ")\n")
mne.Covariance(cov, cov_names, [], [], 1).save(HERE / "lspcov-expected-cov.fif", overwrite=True, verbose="error")
oracle["lspcov"] = {"names": cov_names, "cov": cov.tolist()}

(HERE / "conversion_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n")
print("wrote fixtures and conversion_oracle.json")
