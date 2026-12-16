#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of read_raw_eeglab, read_epochs_eeglab, read_mat_v73 and read_mat_v5 (TASK 29, T29.3).

EEGLAB saves its .set files as MAT-files of MATLAB v5 to v7 by default and as MATLAB v7.3 MAT-files (HDF5) when
they are large or when asked to.

- testing: the v7.3 files of MNE-Python's testing data (EEGLAB/test_raw_h5.set with test_raw.fdt,
  test_raw_onefile_h5.set, test_raw_hdf5.set, test_epochs_h5.set with test_epochs.fdt,
  test_epochs_onefile_h5.set; written by MATLAB). They are not committed (the largest is 5.6 MB); the test reads
  them where MNE's testing data is (MNE_DATA or ~/mne_data).
- testing, before v7.3 (MAT v5, written by MATLAB): EEGLAB/test_raw.set, test_raw_onefile.set, test_epochs.set,
  test_epochs_onefile.set, test_raw_chanloc.set, test_raw_chanloc_fids.set, test_raw_event_duration.set,
  test_raw_2021.set (the fields as variables) and test_raw.cleaned.set.
- generated (committed): small EEGLAB files in MATLAB's v7.3 layout, written here with h5py
  (write_mat73: MATLAB's 512-byte header, MATLAB_class attributes, char arrays as UTF-16, empty arrays as their
  dimensions, structs as groups with MATLAB_fields, struct arrays and cells as references into #refs#), from
  the content of MNE's testing files: raw-h5.set (8 channels with positions and types, 640 samples, events
  with durations, the data in the file), raw_fdt-h5.set with raw_fdt.fdt, fiducials-h5.set (fiducials in
  EEG.chaninfo.nodatchans) and epochs-h5.set with epochs.fdt (two channels, four epochs, epochs with several
  events); the same content as MAT-files of level 5 written with scipy.io.savemat: raw-v5.set (compressed, v7),
  raw_fdt-v5.set, fiducials-v5.set (compressed) and epochs-v5.set; classes-v5.mat and classes-v5c.mat (compressed):
  variables of every class MATLAB saves (numeric classes, logical, complex, char matrices and Unicode text, sparse,
  N-d, empty, cells, struct arrays, nested structs).

MNE-Python bug (1.13.2): the fiducials of EEG.chaninfo.nodatchans are taken as stored (EEGLAB's X anterior,
Y left) while the channels are turned into the head frame as (-Y, X, Z); for fiducials-h5.set, fiducials-v5.set and
test_raw_chanloc_fids.set the oracle holds the fiducials turned alike ("dig") next to MNE-Python's ("dig_mne_python").

eeglab_oracle.json holds what MNE-Python 1.13.2 (with pymatreader) reads from each: channels (names, kinds,
coil types, units, cal, loc), the digitization points (with the fiducials MNE-Python estimates), sfreq, the
SHA-256 of the data in C order, its first values, the annotations (raw) or the events, event_id and tmin
(epochs); and, for the MAT-file readers, variables as h5py (v7.3) and scipy.io.loadmat (v5) read them (class,
dimensions, values).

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
import scipy.io
import scipy.sparse

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
TESTING = ["test_raw_h5.set", "test_raw_onefile_h5.set", "test_raw_hdf5.set", "test_epochs_h5.set",
           "test_epochs_onefile_h5.set"]
TESTING_V5 = ["test_raw.set", "test_raw_onefile.set", "test_epochs.set", "test_epochs_onefile.set",
              "test_raw_chanloc.set", "test_raw_chanloc_fids.set", "test_raw_event_duration.set", "test_raw_2021.set",
              "test_raw.cleaned.set"]
FIDUCIALS = ["fiducials-h5.set", "fiducials-v5.set", "test_raw_chanloc_fids.set"]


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


def to_scipy(value):
    """A value of write_mat73's layout as scipy.io.savemat writes it: struct arrays and cells of 1 x n."""
    if isinstance(value, StructArray):
        keys = list(value[0].keys())
        out = np.zeros((1, len(value)), dtype=[(k, object) for k in keys])
        for i, element in enumerate(value):
            for k in keys:
                out[0, i][k] = to_scipy(element[k])
        return out
    if isinstance(value, Cell):
        out = np.empty((1, len(value)), dtype=object)
        for i, element in enumerate(value):
            out[0, i] = to_scipy(element)
        return out
    if isinstance(value, dict):
        return {k: to_scipy(v) for k, v in value.items()}
    if isinstance(value, str):
        return value
    array = np.asarray(value)
    return np.zeros((0, 0)) if array.size == 0 else array


def write_mat5(path, variables, compress):
    """Write variables as a MAT-file of level 5 (MATLAB v6, or v7 with compression)."""
    scipy.io.savemat(path, {k: to_scipy(v) for k, v in variables.items()}, format="5", do_compression=compress,
                     long_field_names=True, oned_as="row")


def describe_value(value, stored):
    """A variable as scipy.io.loadmat(squeeze_me=False, chars_as_strings=False) reads it: its class with
    mat_dtype=True (value), its imaginary part as stored (stored: mat_dtype=False, which keeps complex numbers)."""
    if scipy.sparse.issparse(value):
        dense = value.toarray()
        return {"class": "logical" if dense.dtype == bool else "double", "sparse": True, "dims": list(dense.shape),
                "values": dense.astype(float).ravel(order="F").tolist()}
    if value.dtype.names is not None:
        return {"class": "struct", "dims": list(value.shape), "fields": list(value.dtype.names),
                "elements": [{k: describe_value(e[k], s[k]) for k in value.dtype.names}
                             for e, s in zip(value.ravel(order="F"), stored.ravel(order="F"))]}
    if value.dtype == object:
        return {"class": "cell", "dims": list(value.shape),
                "cells": [describe_value(e, s) for e, s in zip(value.ravel(order="F"), stored.ravel(order="F"))]}
    if value.dtype.kind == "U":
        rows = ["".join(row) for row in value] if value.ndim == 2 else []
        return {"class": "char", "dims": list(value.shape), "rows": rows}
    classes = {"b": "logical", "f8": "double", "f4": "single", "i1": "int8", "u1": "uint8", "i2": "int16",
               "u2": "uint16", "i4": "int32", "u4": "uint32", "i8": "int64", "u8": "uint64", "c16": "double"}
    key = "b" if value.dtype.kind == "b" else f"{value.dtype.kind}{value.dtype.itemsize}"
    out = {"class": classes[key], "dims": list(value.shape),
           "values": np.real(stored).astype(float).ravel(order="F").tolist()}
    if np.iscomplexobj(stored):
        out["imaginary"] = np.imag(stored).ravel(order="F").tolist()
    return out


def mat5_entries(path, fields=None):
    """The variables of a level 5 MAT-file as scipy.io.loadmat reads them, for read_mat_v5 (of a struct only fields)."""
    variables = scipy.io.loadmat(path, squeeze_me=False, chars_as_strings=False, mat_dtype=True)
    stored = scipy.io.loadmat(path, squeeze_me=False, chars_as_strings=False, mat_dtype=False)
    out = {"variables": [], "values": {}}
    for name, _, cls in scipy.io.whosmat(path):
        out["variables"].append(name)
        value = describe_value(variables[name], stored[name])
        if cls == "logical":  # loadmat reads logical arrays as uint8; whosmat names their class
            value["class"] = "logical"
        if fields is not None and value["class"] == "struct":
            value["elements"] = [{k: v for k, v in e.items() if k in fields} for e in value["elements"]]
        out["values"][name] = value
    return out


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
    write_mat5(HERE / "raw-v5.set", {"EEG": dict(base, filename="raw-v5.set", data=data)}, True)
    data.T.astype("<f4").tofile(HERE / "raw_fdt.fdt")  # channels fastest, as EEGLAB writes
    write_mat73(HERE / "raw_fdt-h5.set", {"EEG": dict(base, filename="raw_fdt-h5.set", data="raw_fdt.fdt")})
    write_mat5(HERE / "raw_fdt-v5.set", {"EEG": dict(base, filename="raw_fdt-v5.set", data="raw_fdt.fdt")}, False)
    # Fiducials in EEG.chaninfo.nodatchans, in EEGLAB's frame (X anterior, Y left) and the unit of the channels
    # (the channels of test_raw_onefile_h5.set are in dm, so these fiducials are too)
    fids = StructArray({"type": "FID", "description": d, "X": x, "Y": y, "Z": 0.0} for d, x, y in
                       (("Nasion", 0.95, 0.0), ("Left periauricular point", 0.0, 0.8),
                        ("Right periauricular point", 0.0, -0.8)))
    write_mat73(HERE / "fiducials-h5.set", {"EEG": dict(base, filename="fiducials-h5.set", data=data,
                                                       chaninfo={"plotrad": np.array([]), "nosedir": "+X",
                                                                 "nodatchans": fids})})
    write_mat5(HERE / "fiducials-v5.set", {"EEG": dict(base, filename="fiducials-v5.set", data=data,
                                                     chaninfo={"plotrad": np.array([]), "nosedir": "+X",
                                                               "nodatchans": fids})}, True)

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
    epochs_eeg = {
        "setname": "MNE-CPP v7.3 epochs fixture", "nbchan": float(ep["nbchan"]), "trials": float(ep["trials"]),
        "pnts": float(ep["pnts"]), "srate": float(ep["srate"]), "xmin": float(ep["xmin"]), "xmax": float(ep["xmax"]),
        "chanlocs": StructArray({"labels": ecl["labels"][i], "X": np.array([]), "Y": np.array([]),
                                 "Z": np.array([])} for i in range(len(ecl["labels"]))),
        "event": epoch_events, "epoch": epochs, "data": "epochs.fdt"}
    write_mat73(HERE / "epochs-h5.set", {"EEG": epochs_eeg})
    write_mat5(HERE / "epochs-v5.set", {"EEG": dict(epochs_eeg, setname="MNE-CPP v5 epochs fixture")}, False)
    data.transpose(2, 1, 0).astype("<f4").tofile(HERE / "epochs.fdt")  # (nbchan, pnts, trials) column-major


def classes_files():
    """MAT-files of level 5 with variables of every class MATLAB saves."""
    struct = np.zeros((1, 2), dtype=[("name", object), ("value", object), ("nested", object)])
    struct[0, 0]["name"], struct[0, 0]["value"], struct[0, 0]["nested"] = "first", np.array([[1.5]]), {"deep": np.array([[7.0, 8.0]])}
    struct[0, 1]["name"], struct[0, 1]["value"], struct[0, 1]["nested"] = "second", np.zeros((0, 0)), {"deep": "text"}
    cell = np.empty((2, 2), dtype=object)
    cell[0, 0], cell[1, 0], cell[0, 1], cell[1, 1] = np.array([[1, 2]], dtype=np.int16), "abc", np.zeros((0, 3)), np.array([[3.0]])
    variables = {
        "m": np.array([[1.0, 2.0, 3.0], [4.0, 5.0, 6.0]]),
        "s": np.array([[1.5, -2.25]], dtype=np.float32),
        "i8": np.array([[-128, 127]], dtype=np.int8), "u8": np.array([[0, 255]], dtype=np.uint8),
        "i16": np.array([[-32768, 32767]], dtype=np.int16), "u16": np.array([[0, 65535]], dtype=np.uint16),
        "i32": np.array([[-2147483648, 2147483647]], dtype=np.int32), "u32": np.array([[0, 4294967295]], dtype=np.uint32),
        "i64": np.array([[-(2**53), 2**53]], dtype=np.int64), "u64": np.array([[0, 2**53]], dtype=np.uint64),
        "b": np.array([[True, False, True]]),
        "z": np.array([[1 + 2j, 3 - 4j]]),
        "e": np.zeros((0, 3)),
        "c": np.array(["ab", "cd"]),
        "u": "\u00e9\u20ac\U0001F600",
        "sp": scipy.sparse.csc_matrix(np.array([[0.0, 5.0], [7.0, 0.0], [0.0, 0.0]])),
        "nd": np.arange(12, dtype=float).reshape(2, 3, 2, order="F"),
        "cl": cell,
        "st": struct,
        "one": {"a": np.array([[1.0]]), "b": "x"},
    }
    scipy.io.savemat(HERE / "classes-v5.mat", variables, format="5", do_compression=False, oned_as="row")
    scipy.io.savemat(HERE / "classes-v5c.mat", variables, format="5", do_compression=True, oned_as="row")


def main():
    generated_files()
    classes_files()
    oracle = {"generator": "make_eeglab_oracle.py", "mne": mne.__version__, "pymatreader": pymatreader.__version__,
              "generated": {}, "testing": {}, "mat": {}, "mat_v5": {}}
    for name in ("raw-h5.set", "raw_fdt-h5.set", "fiducials-h5.set", "epochs-h5.set"):
        oracle["generated"][name] = describe(HERE / name)
        oracle["mat"][name] = mat_entries(HERE / name)
    for name in ("raw-v5.set", "raw_fdt-v5.set", "fiducials-v5.set", "epochs-v5.set"):
        oracle["generated"][name] = describe(HERE / name)
    eeg_fields = ("setname", "nbchan", "pnts", "trials", "srate", "xmin", "chanlocs", "event", "epoch")
    for name in ("classes-v5.mat", "classes-v5c.mat"):
        oracle["mat_v5"][name] = mat5_entries(HERE / name)
    for name in ("raw-v5.set", "epochs-v5.set"):
        oracle["mat_v5"][name] = mat5_entries(HERE / name, eeg_fields)
    testing = Path(mne.datasets.testing.data_path(download=False)) / "EEGLAB"
    for name in TESTING:
        oracle["testing"][name] = describe(testing / name)
        oracle["mat"][name] = mat_entries(testing / name)
    for name in TESTING_V5:
        oracle["testing"][name] = describe(testing / name)
    oracle["mat_v5"]["test_raw.set"] = mat5_entries(testing / "test_raw.set", eeg_fields)
    # MNE-Python 1.13.2 keeps the fiducials of nodatchans in EEGLAB's frame (X anterior, Y left) while it turns the
    # channels into its head frame as (-Y, X, Z); the oracle holds the fiducials turned alike, as MNE-CPP reads them
    for name in FIDUCIALS:
        path = HERE / name if name in oracle["generated"] else testing / name
        info = (oracle["generated"].get(name) or oracle["testing"][name])["info"]
        info["dig_mne_python"] = [dict(d) for d in info["dig"]]
        ch0 = info["chs"][0]["loc"][:3]
        raw0 = pymatreader.read_mat(path)["EEG"]["chanlocs"]
        scale = np.linalg.norm(ch0) / np.linalg.norm([raw0["X"][0], raw0["Y"][0], raw0["Z"][0]])  # the file's unit
        for d in info["dig"]:
            if d["kind"] == 1:
                x, y, z = d["r"]
                d["r"] = [float(-y * scale) if y else 0.0, float(x * scale), float(z * scale)]
    oracle["testing_version"] = (testing.parent / "version.txt").read_text().strip()
    (HERE / "eeglab_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
