#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the epochs files and the MNE-Python oracle of mne.read_epochs and mne_bids.read_epochs_bids.

- sample-epo.fif: epochs of mne-cpp-test-data's MEG/sample/sample_audvis_trunc_raw.fif (24 channels: gradiometers,
  magnetometers, EEG with a bad one, EOG; decimated by 4), four event ids with "/" in their names, tmin -0.1 s,
  tmax 0.3 s, baseline (None, 0), a peak-to-peak rejection of EEG that drops epochs (drop_log with channel names),
  metadata (strings, integers, floats, booleans, a missing value), two annotations of the raw data, the PCA and EEG
  average reference projectors active (proj=True), saved as float32.
- noproj-epo.fif: the same epochs with proj=False (the projectors inactive and not applied), without metadata, saved
  as float64; read_epochs with proj=True applies them.
- bids/: a BIDS dataset of epoched recordings (RecordingType "epoched"): sub-01/meg/sub-01_task-audvis_meg.fif (a copy
  of sample-epo.fif, two bad channels and STI 014 typed MISC in channels.tsv, PowerLineFrequency 60 in the sidecar,
  its acquisition time in sub-01_scans.tsv),
  sub-01/eeg/sub-01_task-trials_eeg.set (the EEGLAB epochs of ../test_io_eeglab_python, MAT v5), and
  sub-01/eeg/sub-01_task-tiles_eeg.edf, a continuous EDF file written here with EpochLength 0.5 s, read with the
  trials of events.tsv (task tiles) and without one (task fixed: equally long trials one after another).

epochs_oracle.json holds what MNE-Python 1.13.2 (with pandas for the metadata) and mne-bids 0.21.0 read: the
channels (names, kinds, coil types, units), sfreq, bads, line frequency, the projectors and whether they are active,
the events, event_id in its order, tmin, tmax, times, baseline, selection, drop_log, metadata as the JSON records
MNE-Python stores, the annotations, reject and flat, and the data: its SHA-256 (little-endian float64) and, where
it is computed (projected, or read from EDF), the values of the first three epochs and per channel the sum and the
largest magnitude over all epochs.

"bids_variants" holds what mne-bids reads from copies of bids/ with other sidecars (events.tsv, scans.tsv,
channels.tsv; see VARIANTS), with the files that differ.

Run from this directory with the pinned reference environment (with pandas and mne-bids):

    python make_epochs_oracle.py              # everything
    python make_epochs_oracle.py --variants   # only the variants of the BIDS dataset
"""

import hashlib
import json
import shutil
import tempfile
import sys
from pathlib import Path

import mne
import numpy as np
import pandas as pd
from mne_bids import BIDSPath, read_epochs_bids

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
RAW = Path(__file__).resolve().parents[4] / "resources" / "data" / "mne-cpp-test-data" / "MEG" / "sample" / \
    "sample_audvis_trunc_raw.fif"
EEGLAB = HERE.parent.parent / "test_io_eeglab_python" / "data"
PICKS = ["MEG 0112", "MEG 0113", "MEG 0111", "MEG 0122", "MEG 0123", "MEG 0121", "MEG 1312", "MEG 1313", "MEG 1311",
         "MEG 2442", "MEG 2443", "MEG 2441", "EEG 001", "EEG 002", "EEG 003", "EEG 004", "EEG 005", "EEG 053",
         "EEG 054", "EEG 055", "EEG 056", "EEG 057", "EOG 061", "STI 014"]
EVENT_ID = {"auditory/left": 1, "auditory/right": 2, "visual/left": 3, "visual/right": 4}


def make_epochs(proj):
    raw = mne.io.read_raw_fif(RAW, preload=True)
    events = mne.find_events(raw, stim_channel="STI 014")
    raw.pick(PICKS)
    with raw.info._unlock():
        raw.info["hpi_meas"] = []  # the HPI recordings in the info would be 3 MB
    raw.set_annotations(mne.Annotations([3.5, 9.25], [0.5, 0.0], ["blink", "cough"]))
    metadata = pd.DataFrame({
        "trial": np.arange(len(events)), "side": ["left" if e % 2 else "right" for e in events[:, 2]],
        "rt": np.linspace(0.25, 0.6, len(events)), "correct": [bool(i % 3) for i in range(len(events))],
        "note": [None if i == 2 else f"n{i}" for i in range(len(events))]})
    keep = np.isin(events[:, 2], list(EVENT_ID.values()))
    epochs = mne.Epochs(raw, events[keep], EVENT_ID, tmin=-0.1, tmax=0.3, baseline=(None, 0),
                        reject=dict(eeg=60e-6), flat=dict(grad=1e-15), decim=4, proj=proj, preload=True,
                        metadata=metadata[keep].reset_index(drop=True) if proj else None)
    epochs.drop_bad()
    epochs.set_annotations(raw.annotations)  # Epochs do not take them from the raw data
    return epochs


def sha(array):
    return hashlib.sha256(np.ascontiguousarray(array, dtype="<f8").tobytes()).hexdigest()


def number(value):
    return None if np.isnan(value) else float(value)


def describe(epochs, with_values):
    data = epochs.get_data()
    out = {
        "ch_names": epochs.ch_names,
        "kinds": [int(ch["kind"]) for ch in epochs.info["chs"]],
        "coil_types": [int(ch["coil_type"]) for ch in epochs.info["chs"]],
        "units": [int(ch["unit"]) for ch in epochs.info["chs"]],
        "sfreq": float(epochs.info["sfreq"]),
        "bads": list(epochs.info["bads"]),
        "line_freq": epochs.info["line_freq"],
        "projs": [{"desc": p["desc"], "active": bool(p["active"])} for p in epochs.info["projs"]],
        "events": epochs.events.ravel().tolist(),
        "event_id": [[k, int(v)] for k, v in epochs.event_id.items()],
        "tmin": float(epochs.tmin), "tmax": float(epochs.tmax), "times": epochs.times.tolist(),
        "baseline": None if epochs.baseline is None else [None if b is None else float(b) for b in epochs.baseline],
        "selection": epochs.selection.tolist(),
        "drop_log": [list(d) for d in epochs.drop_log],
        "metadata": None if epochs.metadata is None else
        json.loads(epochs.metadata.reset_index().to_json(orient="records")),
        "annotations": [{"onset": float(a["onset"]), "duration": float(a["duration"]), "description": a["description"]}
                        for a in (epochs.annotations or [])],
        "reject": epochs.reject, "flat": epochs.flat,
        "meas_date_us": None if epochs.info["meas_date"] is None else
        int(round(epochs.info["meas_date"].timestamp() * 1e6)),
        "shape": list(data.shape), "sha256": sha(data),
    }
    if with_values:  # the first three epochs, and per channel the sum and largest magnitude over all epochs
        out["data_head"] = [number(v) for v in data[:3].ravel()]
        out["channel_sum"] = [float(v) for v in data.sum(axis=(0, 2))]
        out["channel_absmax"] = [float(v) for v in np.abs(data).max(axis=(0, 2))]
    return out


def write_edf(path, data, ch_names, sfreq, units="uV"):
    """A continuous EDF file of int16 records of 1 s (data in units, at most +-3000)."""
    n_ch, n = data.shape
    per_record = int(sfreq)
    n_records = n // per_record
    pmin, pmax, dmin, dmax = -3276.8, 3276.7, -32768, 32767

    def field(text, width):
        return text.encode("ascii").ljust(width)[:width]

    header = field("0", 8) + field("X X X X", 80) + field("Startdate 01-JAN-2020 X X X", 80) + \
        field("01.01.20", 8) + field("10.00.00", 8) + field(str(256 * (n_ch + 1)), 8) + field("", 44) + \
        field(str(n_records), 8) + field("1", 8) + field(str(n_ch), 4)
    columns = [(16, [c for c in ch_names]), (80, [""] * n_ch), (8, [units] * n_ch), (8, [f"{pmin}"] * n_ch),
               (8, [f"{pmax}"] * n_ch), (8, [str(dmin)] * n_ch), (8, [str(dmax)] * n_ch), (80, [""] * n_ch),
               (8, [str(per_record)] * n_ch), (32, [""] * n_ch)]
    for width, values in columns:
        header += b"".join(field(v, width) for v in values)
    digital = np.round((data - pmin) / (pmax - pmin) * (dmax - dmin) + dmin).astype("<i2")
    with open(path, "wb") as f:
        f.write(header)
        for r in range(n_records):
            for c in range(n_ch):
                f.write(digital[c, r * per_record:(r + 1) * per_record].tobytes())


def write_bids():
    root = HERE / "bids"
    shutil.rmtree(root, ignore_errors=True)
    (root / "sub-01" / "meg").mkdir(parents=True)
    (root / "sub-01" / "eeg").mkdir(parents=True)
    (root / "dataset_description.json").write_text(json.dumps(
        {"Name": "MNE-CPP epoched recordings", "BIDSVersion": "1.10.0", "DatasetType": "raw"}, indent=2) + "\n")
    (root / "participants.tsv").write_text("participant_id\tage\tsex\nsub-01\t30\tF\n")
    meg = root / "sub-01" / "meg"
    shutil.copyfile(HERE / "sample-epo.fif", meg / "sub-01_task-audvis_meg.fif")
    (meg / "sub-01_task-audvis_meg.json").write_text(json.dumps(
        {"TaskName": "audvis", "RecordingType": "epoched", "PowerLineFrequency": 60, "SamplingFrequency": 150.15,
         "DewarPosition": "upright", "SoftwareFilters": "n/a", "DigitizedLandmarks": False,
         "DigitizedHeadPoints": False}, indent=2) + "\n")
    epochs = mne.read_epochs(HERE / "sample-epo.fif")
    rows = ["name\ttype\tunits\tstatus"]
    for ch in epochs.info["chs"]:
        name = ch["ch_name"]
        kind = {1: "MEGGRADPLANAR" if ch["unit"] == 201 else "MEGMAG", 2: "EEG", 202: "EOG", 3: "TRIG"}[ch["kind"]]
        if name == "EOG 061":
            kind = "VEOG"
        if name == "STI 014":
            kind = "MISC"
        unit = {1: "T/m" if ch["unit"] == 201 else "T", 2: "V", 202: "V", 3: "n/a"}[ch["kind"]]
        status = "bad" if name in ("EEG 053", "MEG 0113") else "good"
        rows.append(f"{name}\t{kind}\t{unit}\t{status}")
    (meg / "sub-01_task-audvis_channels.tsv").write_text("\n".join(rows) + "\n")
    (root / "sub-01" / "sub-01_scans.tsv").write_text(
        "filename\tacq_time\nmeg/sub-01_task-audvis_meg.fif\t2021-03-04T05:06:07.123456Z\n"
        "eeg/sub-01_task-tiles_eeg.edf\tn/a\n")

    eeg = root / "sub-01" / "eeg"
    shutil.copyfile(EEGLAB / "epochs-v5.set", eeg / "sub-01_task-trials_eeg.set")
    shutil.copyfile(EEGLAB / "epochs.fdt", eeg / "sub-01_task-trials_eeg.fdt")
    (eeg / "sub-01_task-trials_eeg.json").write_text(json.dumps(
        {"TaskName": "trials", "RecordingType": "epoched", "PowerLineFrequency": 50, "EEGReference": "n/a",
         "SamplingFrequency": 128, "SoftwareFilters": "n/a"}, indent=2) + "\n")
    trials = mne.read_epochs_eeglab(eeg / "sub-01_task-trials_eeg.set")
    (eeg / "sub-01_task-trials_channels.tsv").write_text(
        "name\ttype\tunits\tstatus\n" + "".join(f"{c}\t{'EOG' if i == 1 else 'EEG'}\tuV\tgood\n"
                                               for i, c in enumerate(trials.ch_names)))

    rng = np.random.default_rng(161226)
    sfreq = 200.0
    names = ["Fz", "Cz", "Pz", "EOG"]
    data = np.cumsum(rng.normal(0, 20, (len(names), int(6 * sfreq))), axis=1)
    data -= data.mean(axis=1, keepdims=True)
    data = np.clip(data, -3000, 3000)
    for task in ("tiles", "fixed"):
        write_edf(eeg / f"sub-01_task-{task}_eeg.edf", data, names, sfreq)
        (eeg / f"sub-01_task-{task}_eeg.json").write_text(json.dumps(
            {"TaskName": task, "RecordingType": "epoched", "EpochLength": 0.5, "PowerLineFrequency": 50,
             "EEGReference": "Cz", "SamplingFrequency": sfreq, "SoftwareFilters": "n/a"}, indent=2) + "\n")
        (eeg / f"sub-01_task-{task}_channels.tsv").write_text(
            "name\ttype\tunits\tstatus\nFz\tEEG\tuV\tgood\nCz\tEEG\tuV\tbad\nPz\tEEG\tuV\tgood\nEOG\tHEOG\tuV\tgood\n")
    (eeg / "sub-01_task-tiles_events.tsv").write_text(
        "onset\tduration\ttrial_type\tvalue\tsample\n"
        "0.5\t0.5\tgo\t1\t100\n1.25\t0.5\tstop\t2\t250\n2.0\t0.5\tgo\t1\t400\n4.0\t0.5\tgo/fast\t3\t800\n"
        "5.75\t0.5\tstop\t2\t1150\n")


# Variants of the BIDS dataset that exercise the sidecars: each replaces (or with None removes) files of a copy of bids/
# and reads one recording; the test writes the same files into its own copy
VARIANTS = {
    # events.tsv: a type of several values becomes type/value, rows without onset or type are left out, a trial
    # beyond the end of the recording is dropped
    "events-values": ("eeg/tiles.edf", {"sub-01/eeg/sub-01_task-tiles_events.tsv":
                      "onset\tduration\ttrial_type\tvalue\n0.5\t0.5\tgo\t1\n1.25\t0.5\tstop\t2\n2.0\t0.5\tgo\t3\n"
                      "n/a\t0.5\tgo\t1\n4.0\t0.5\tn/a\t5\n5.75\t0.5\tstop\t2\n"}),
    # stim_type instead of trial_type, no value
    "events-stim-type": ("eeg/tiles.edf", {"sub-01/eeg/sub-01_task-tiles_events.tsv":
                         "onset\tduration\tstim_type\n0.5\t0.5\tface\n1.5\t0.5\thouse\n3.0\t0.5\tface\n"}),
    # trial_type without a value in any row: the value names the trials
    "events-codes": ("eeg/tiles.edf", {"sub-01/eeg/sub-01_task-tiles_events.tsv":
                     "onset\tduration\ttrial_type\tvalue\n0.5\t0.5\tn/a\t7\n2.5\t0.5\tn/a\t8\n"}),
    # no column that names the trials
    "events-unnamed": ("eeg/tiles.edf", {"sub-01/eeg/sub-01_task-tiles_events.tsv":
                       "onset\tduration\n1.0\t0.5\n2.0\t0.5\n"}),
    # FieldTrip's begSample (1-based) instead of sample
    "events-begsample": ("eeg/tiles.edf", {"sub-01/eeg/sub-01_task-tiles_events.tsv":
                         "onset\tduration\ttrial_type\tbegSample\n0.5\t0.5\tgo\t101\n2.0\t0.5\tstop\t401\n"}),
    # scans.tsv: an acquisition time with an offset from UTC, an impossible date, a recording it does not list
    "scans-offset": ("meg/audvis.fif", {"sub-01/sub-01_scans.tsv":
                     "filename\tacq_time\nmeg/sub-01_task-audvis_meg.fif\t2021-03-04T07:06:07.25+02:00\n"}),
    "scans-invalid": ("meg/audvis.fif", {"sub-01/sub-01_scans.tsv":
                      "filename\tacq_time\nmeg/sub-01_task-audvis_meg.fif\t2021-02-30T05:06:07\n"}),
    "scans-unlisted": ("meg/audvis.fif", {"sub-01/sub-01_scans.tsv":
                       "filename\tacq_time\neeg/sub-01_task-tiles_eeg.edf\t2021-03-04T05:06:07Z\n"}),
    # channels.tsv without the stimulus channel (dropped from the data), with a type and a unit BIDS does not know;
    # the same in another order, which mne-bids refuses (on_ch_mismatch="raise")
    "channels-no-stim": ("meg/audvis.fif", {"sub-01/meg/sub-01_task-audvis_channels.tsv": "no-stim"}),
    "channels-other-order": ("meg/audvis.fif", {"sub-01/meg/sub-01_task-audvis_channels.tsv": "other-order"}),
}


def variant_channels(root, order):
    """A channels.tsv made from the one of bids/: without STI 014, EOG 061 of type BLINK in volt, reversed or not."""
    rows = (root / "sub-01" / "meg" / "sub-01_task-audvis_channels.tsv").read_text().splitlines()
    body = [r for r in rows[1:] if not r.startswith("STI 014")]
    body = [r.replace("VEOG", "BLINK").replace("\tV\t", "\tvolt\t") if r.startswith("EOG 061") else r for r in body]
    if order == "other-order":
        body = body[::-1]
    return "\n".join([rows[0]] + body) + "\n"


def read_variants():
    out = {}
    for key, (recording, files) in VARIANTS.items():
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "bids"
            shutil.copytree(HERE / "bids", root)
            written = {}
            for rel, content in files.items():
                if content in ("no-stim", "other-order"):
                    content = variant_channels(HERE / "bids", content)
                (root / rel).write_text(content)
                written[rel] = content
            datatype, rest = recording.split("/")
            task, ext = rest.split(".")
            path = BIDSPath(root=root, subject="01", task=task, datatype=datatype, suffix=datatype,
                            extension="." + ext)
            try:
                expected = describe(read_epochs_bids(path), with_values=True)
                if ext == "fif":  # the values of these epochs are checked with bids/; here their sums suffice
                    expected["data_head"] = []
            except Exception as error:  # mne-bids refuses the recording
                expected = {"error": type(error).__name__, "message": str(error)}
            out[key] = {"recording": recording, "files": written, "expected": expected}
            print(key, expected.get("error", f"{len(expected.get('events', [])) // 3} epochs, event_id "
                                             f"{expected.get('event_id')}, meas_date {expected.get('meas_date_us')}"))
    return out


def main():
    make_epochs(True).save(HERE / "sample-epo.fif", overwrite=True)
    make_epochs(False).save(HERE / "noproj-epo.fif", overwrite=True, fmt="double")
    oracle = {"mne": mne.__version__, "pandas": pd.__version__, "files": {}, "bids": {}}
    for name, proj in (("sample-epo.fif", True), ("sample-epo.fif", False), ("noproj-epo.fif", True),
                       ("noproj-epo.fif", False)):
        oracle["files"][f"{name}:{'proj' if proj else 'noproj'}"] = describe(
            mne.read_epochs(HERE / name, proj=proj), with_values=proj)
    write_bids()
    for datatype, task, ext in (("meg", "audvis", ".fif"), ("eeg", "trials", ".set"), ("eeg", "tiles", ".edf"),
                                ("eeg", "fixed", ".edf")):
        path = BIDSPath(root=HERE / "bids", subject="01", task=task, datatype=datatype, suffix=datatype,
                        extension=ext)
        oracle["bids"][f"{datatype}/{task}{ext}"] = describe(read_epochs_bids(path), with_values=True)
    oracle["bids_variants"] = read_variants()
    (HERE / "epochs_oracle.json").write_text(json.dumps(oracle, indent=None) + "\n", encoding="utf-8")


if __name__ == "__main__":
    if sys.argv[1:] == ["--variants"]:  # only the variants, the committed files and the rest of the oracle kept
        current = json.loads((HERE / "epochs_oracle.json").read_text(encoding="utf-8"))
        current["bids_variants"] = read_variants()
        (HERE / "epochs_oracle.json").write_text(json.dumps(current, indent=None) + "\n", encoding="utf-8")
    else:
        main()
