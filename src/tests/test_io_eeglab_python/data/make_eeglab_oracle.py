#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of read_raw_eeglab, read_epochs_eeglab and read_mat_v73 (TASK 29, T29.3).

EEGLAB saves its .set files as MATLAB v7.3 MAT-files (HDF5) when they are large or when asked to.

- testing: the v7.3 files of MNE-Python's testing data (EEGLAB/test_raw_h5.set with test_raw.fdt,
  test_raw_onefile_h5.set, test_raw_hdf5.set, test_epochs_h5.set with test_epochs.fdt,
  test_epochs_onefile_h5.set; written by MATLAB). They are not committed (the largest is 5.6 MB); the test reads
  them where MNE's testing data is (MNE_DATA or ~/mne_data).
- generated (committed): small EEGLAB files in MATLAB's v7.3 layout, written here with h5py
  (write_mat73: MATLAB's 512-byte header, MATLAB_class attributes, char arrays as UTF-16, empty arrays as their
  dimensions, structs as groups with MATLAB_fields, struct arrays and cells as references into #refs#), from
  the content of MNE's testing files: raw-h5.set (8 channels with positions and types, 640 samples, events
  with durations, the data in the file), raw_fdt-h5.set with raw_fdt.fdt, fiducials-h5.set (fiducials in
  EEG.chaninfo.nodatchans) and epochs-h5.set with epochs.fdt (two channels, four epochs, epochs with several
  events).

MNE-Python bug (1.13.2): the fiducials of EEG.chaninfo.nodatchans are taken as stored (EEGLAB's X anterior,
Y left) while the channels are turned into the head frame as (-Y, X, Z); for fiducials-h5.set the oracle holds
the fiducials turned alike ("dig") next to MNE-Python's ("dig_mne_python").

eeglab_oracle.json holds what MNE-Python 1.13.2 (with pymatreader) reads from each: channels (names, kinds,
coil types, units, cal, loc), the digitization points (with the fiducials MNE-Python estimates), sfreq, the
SHA-256 of the data in C order, its first values, the annotations (raw) or the events, event_id and tmin
(epochs); and, for the MAT-file reader, variables as h5py reads them (class, dimensions, values).

Run from this directory with the pinned reference environment (with pymatreader):

    python make_eeglab_oracle.py
"""

import hashlib
import json
import sys
from pathlib import Path

import h5py
import mne
import numpy as np
import pymatreader

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
TESTING = ["test_raw_h5.set", "test_raw_onefile_h5.set", "test_raw_hdf5.set", "test_epochs_h5.set",
           "test_epochs_onefile_h5.set"]


class StructArray(list):
    """A MATLAB struct array: a list of dicts with the same keys."""


class Cell(list):
    """A MATLAB cell array."""


def write_mat73(path, variables):
    """Write variables in the layout of MATLAB's save -v7.3."""
    counter = [0]

    def ref_name():
        counter[0] += 1
        return f"{counter[0]:x}"

    def set_fields(obj, names):
        vlen = h5py.vlen_dtype(np.dtype("S1"))
        out = np.empty(len(names), dtype=object)
        for i, name in enumerate(names):
            out[i] = np.array([bytes([c]) for c in name.encode()], dtype="S1")
        obj.attrs.create("MATLAB_fields", data=out, dtype=vlen)

    def put(group, name, value, refs):
        if isinstance(value, str):
            if not value:
                ds = group.create_dataset(name, data=np.array([0, 0], dtype=np.uint64))
                ds.attrs["MATLAB_class"] = np.bytes_("char")
                ds.attrs["MATLAB_empty"] = np.uint8(1)
                return ds
            ds = group.create_dataset(name, data=np.array([[ord(c)] for c in value], dtype=np.uint16))
            ds.attrs["MATLAB_class"] = np.bytes_("char")
            ds.attrs["MATLAB_int_decode"] = np.int32(2)
            return ds
        if isinstance(value, StructArray):
            g = group.create_group(name)
            g.attrs["MATLAB_class"] = np.bytes_("struct")
            keys = list(value[0].keys())
            set_fields(g, keys)
            for key in keys:
                targets = []
                for element in value:
                    child = ref_name()
                    put(refs, child, element[key], refs)
                    targets.append(refs[child].ref)
                g.create_dataset(key, data=np.array(targets, dtype=h5py.ref_dtype).reshape(-1, 1))
            return g
        if isinstance(value, Cell):
            targets = []
            for element in value:
                child = ref_name()
                put(refs, child, element, refs)
                targets.append(refs[child].ref)
            ds = group.create_dataset(name, data=np.array(targets, dtype=h5py.ref_dtype).reshape(-1, 1))
            ds.attrs["MATLAB_class"] = np.bytes_("cell")
            return ds
        if isinstance(value, dict):
            g = group.create_group(name)
            g.attrs["MATLAB_class"] = np.bytes_("struct")
            set_fields(g, list(value.keys()))
            for key, element in value.items():
                put(g, key, element, refs)
            return g
        array = np.asarray(value)
        cls = {np.dtype("float32"): "single"}.get(array.dtype, "double")
        array = array.astype(np.float32 if cls == "single" else np.float64)
        if array.ndim == 0:
            array = array.reshape(1, 1)
        elif array.ndim == 1:
            array = array.reshape(1, -1)
        if array.size == 0:
            ds = group.create_dataset(name, data=np.array(array.shape[::-1], dtype=np.uint64))
            ds.attrs["MATLAB_class"] = np.bytes_(cls)
            ds.attrs["MATLAB_empty"] = np.uint8(1)
            return ds
        ds = group.create_dataset(name, data=array.T)  # MATLAB's column-major order: HDF5 has the axes reversed
        ds.attrs["MATLAB_class"] = np.bytes_(cls)
        return ds

    with h5py.File(path, "w", userblock_size=512) as f:
        refs = f.create_group("#refs#")
        for name, value in variables.items():
            put(f, name, value, refs)
    header = b"MATLAB 7.3 MAT-file, Platform: MNE-CPP test fixture (h5py), Created on: 2026-12-15 HDF5 schema 1.00 ."
    header = header.ljust(116, b" ") + b"\x00" * 8 + b"\x00\x02" + b"IM"
    with open(path, "r+b") as fh:
        fh.write(header)


def sha256(array, dtype="<f8"):
    return hashlib.sha256(np.ascontiguousarray(array, dtype=dtype).tobytes()).hexdigest()


def info_entry(info):
    return {
        "sfreq": float(info["sfreq"]),
        "chs": [{"name": ch["ch_name"], "kind": int(ch["kind"]), "coil_type": int(ch["coil_type"]),
                 "unit": int(ch["unit"]), "cal": float(ch["cal"]), "coord_frame": int(ch["coord_frame"]),
                 "loc": [None if np.isnan(x) else float(x) for x in ch["loc"]]} for ch in info["chs"]],
        "dig": [{"kind": int(d["kind"]), "ident": int(d["ident"]), "coord_frame": int(d["coord_frame"]),
                 "r": [None if np.isnan(x) else float(x) for x in d["r"]]} for d in (info["dig"] or [])],
    }


def describe(path):
    try:
        raw = mne.io.read_raw_eeglab(path, preload=True)
        data = raw.get_data()
        return {"kind": "raw", "info": info_entry(raw.info), "n_times": int(raw.n_times),
                "data": {"shape": list(data.shape), "sha256": sha256(data), "first": data[:, :3].ravel().tolist()},
                "annotations": {"onset": raw.annotations.onset.tolist(), "duration": raw.annotations.duration.tolist(),
                                "description": list(raw.annotations.description)}}
    except TypeError:
        epochs = mne.read_epochs_eeglab(path)
        data = epochs.get_data()
        return {"kind": "epochs", "info": info_entry(epochs.info), "tmin": float(epochs.tmin),
                "times": epochs.times.tolist(),
                "data": {"shape": list(data.shape), "sha256": sha256(data), "first": data[0, :, :3].ravel().tolist()},
                "events": epochs.events.ravel().tolist(), "event_id": dict(epochs.event_id)}


def mat_entries(path):
    """Variables as h5py reads them, for read_mat_v73."""
    out = {}
    with h5py.File(path) as f:
        eeg = f["EEG"]
        for key in ("srate", "nbchan", "pnts", "trials", "xmin"):
            out[key] = {"class": eeg[key].attrs["MATLAB_class"].decode(), "dims": list(eeg[key].shape[::-1]),
                        "values": eeg[key][()].T.ravel(order="F").tolist()}
        for key in ("setname", "filename"):
            if key not in eeg:
                continue
            ds = eeg[key]
            if "MATLAB_empty" in ds.attrs:
                out[key] = {"class": "char", "dims": [0, 0], "text": ""}
            else:
                out[key] = {"class": "char", "dims": list(ds.shape[::-1]),
                            "text": "".join(chr(c) for c in ds[()].T.ravel(order="F"))}
        if isinstance(eeg["event"], h5py.Group):
            types = []
            for ref in eeg["event"]["type"][()].ravel():
                ds = f[ref]
                types.append("".join(chr(c) for c in ds[()].T.ravel(order="F")) if ds.attrs["MATLAB_class"] == b"char"
                             else float(ds[()].ravel()[0]))
            out["event.type"] = {"dims": list(eeg["event"]["type"].shape[::-1]), "values": types}
        out["EEG.fields"] = [b"".join(name).decode() for name in eeg.attrs["MATLAB_fields"]]
    return out


def generated_files():
    testing = Path(mne.datasets.testing.data_path(download=False)) / "EEGLAB"
    eeg = pymatreader.read_mat(testing / "test_raw_onefile_h5.set")["EEG"]
    keep = 8
    n = 640
    cl = eeg["chanlocs"]
    chanlocs = StructArray({"labels": cl["labels"][i], "type": "EEG" if i != 1 else "EOG", "X": float(cl["X"][i]),
                            "Y": float(cl["Y"][i]), "Z": float(cl["Z"][i]), "theta": float(cl["theta"][i]),
                            "radius": float(cl["radius"][i])} for i in range(keep))
    ev = eeg["event"]
    events = StructArray({"type": ev["type"][i], "latency": float(ev["latency"][i]), "duration": float(i % 3),
                          "urevent": float(ev["urevent"][i])} for i in range(len(ev["type"])) if ev["latency"][i] < n)
    data = np.asarray(eeg["data"], dtype=np.float32)[:keep, :n]
    base = {"setname": "MNE-CPP v7.3 fixture", "filename": "raw-h5.set", "filepath": "", "nbchan": float(keep),
            "trials": 1.0, "pnts": float(n), "srate": float(eeg["srate"]), "xmin": 0.0,
            "xmax": (n - 1) / float(eeg["srate"]), "times": np.array([]), "chanlocs": chanlocs,
            "chaninfo": {"plotrad": np.array([]), "nosedir": "+X"}, "ref": "common", "event": events,
            "epoch": np.array([]), "comments": "Derived from MNE-Python's testing data test_raw_onefile_h5.set"}
    write_mat73(HERE / "raw-h5.set", {"EEG": dict(base, data=data)})
    data.T.astype("<f4").tofile(HERE / "raw_fdt.fdt")  # channels fastest, as EEGLAB writes
    write_mat73(HERE / "raw_fdt-h5.set", {"EEG": dict(base, filename="raw_fdt-h5.set", data="raw_fdt.fdt")})
    # Fiducials in EEG.chaninfo.nodatchans, in EEGLAB's frame (X anterior, Y left) and the unit of the channels
    # (the channels of test_raw_onefile_h5.set are in dm, so these fiducials are too)
    fids = StructArray({"type": "FID", "description": d, "X": x, "Y": y, "Z": 0.0} for d, x, y in
                       (("Nasion", 0.95, 0.0), ("Left periauricular point", 0.0, 0.8),
                        ("Right periauricular point", 0.0, -0.8)))
    write_mat73(HERE / "fiducials-h5.set", {"EEG": dict(base, filename="fiducials-h5.set", data=data,
                                                       chaninfo={"plotrad": np.array([]), "nosedir": "+X",
                                                                 "nodatchans": fids})})

    ep = pymatreader.read_mat(testing / "test_epochs_onefile_h5.set")["EEG"]
    e = ep["event"]
    epoch_events = StructArray({"type": e["type"][i], "latency": float(e["latency"][i]),
                                "duration": float(e["duration"][i]), "epoch": float(e["epoch"][i])}
                               for i in range(len(e["type"])))
    pe = ep["epoch"]
    epochs = StructArray({"event": pe["event"][i],
                          "eventtype": Cell(pe["eventtype"][i]) if isinstance(pe["eventtype"][i], list)
                          else Cell([pe["eventtype"][i]]),
                          "eventlatency": Cell(pe["eventlatency"][i]) if isinstance(pe["eventlatency"][i], list)
                          else Cell([pe["eventlatency"][i]])} for i in range(len(pe["eventtype"])))
    ecl = ep["chanlocs"]
    data = np.asarray(ep["data"], dtype=np.float32)
    write_mat73(HERE / "epochs-h5.set", {"EEG": {
        "setname": "MNE-CPP v7.3 epochs fixture", "nbchan": float(ep["nbchan"]), "trials": float(ep["trials"]),
        "pnts": float(ep["pnts"]), "srate": float(ep["srate"]), "xmin": float(ep["xmin"]), "xmax": float(ep["xmax"]),
        "chanlocs": StructArray({"labels": ecl["labels"][i], "X": np.array([]), "Y": np.array([]),
                                 "Z": np.array([])} for i in range(len(ecl["labels"]))),
        "event": epoch_events, "epoch": epochs, "data": "epochs.fdt"}})
    data.transpose(2, 1, 0).astype("<f4").tofile(HERE / "epochs.fdt")  # (nbchan, pnts, trials) column-major


def main():
    generated_files()
    oracle = {"generator": "make_eeglab_oracle.py", "mne": mne.__version__, "pymatreader": pymatreader.__version__,
              "generated": {}, "testing": {}, "mat": {}}
    for name in ("raw-h5.set", "raw_fdt-h5.set", "fiducials-h5.set", "epochs-h5.set"):
        oracle["generated"][name] = describe(HERE / name)
        oracle["mat"][name] = mat_entries(HERE / name)
    # MNE-Python 1.13.2 keeps the fiducials of nodatchans in EEGLAB's frame (X anterior, Y left) while it turns the
    # channels into its head frame as (-Y, X, Z); the oracle holds the fiducials turned alike, as MNE-CPP reads them
    info = oracle["generated"]["fiducials-h5.set"]["info"]
    info["dig_mne_python"] = [dict(d) for d in info["dig"]]
    ch0 = info["chs"][0]["loc"][:3]
    raw0 = pymatreader.read_mat(HERE / "fiducials-h5.set")["EEG"]["chanlocs"]
    scale = np.linalg.norm(ch0) / np.linalg.norm([raw0["X"][0], raw0["Y"][0], raw0["Z"][0]])  # the unit of the file
    for d in info["dig"]:
        if d["kind"] == 1:
            x, y, z = d["r"]
            d["r"] = [float(-y * scale) if y else 0.0, float(x * scale), float(z * scale)]
    testing = Path(mne.datasets.testing.data_path(download=False)) / "EEGLAB"
    for name in TESTING:
        oracle["testing"][name] = describe(testing / name)
        oracle["mat"][name] = mat_entries(testing / name)
    oracle["testing_version"] = (testing.parent / "version.txt").read_text().strip()
    (HERE / "eeglab_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
