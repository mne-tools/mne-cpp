#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the input file and the MNE-Python anonymization oracle of test_mne_anonymize.

phi_raw.fif is a small raw file (three EEG channels, 100 samples) carrying every piece of personal and site
information MNE-Python stores in a FIFF file: measurement date with microseconds, file and measurement IDs with a
MAC address, subject info, experimenter, description, project ID and name, device info, helium info, UTC offset,
an EEG digitization and one annotation.

anonymize_oracle.json holds the fields MNE-Python reads back from that file ("input") and from the files
Raw.anonymize() writes for it, once with the default (the measurement date moves to 2000-01-01 00:00:00 UTC, every
other date by the same time span; "default") and once with daysback=35 ("daysback"). Dates are [secs, usecs] since
the epoch, birthdays Julian day numbers.

Run from this directory: python make_anonymize_oracle.py
"""

import datetime
import json
import sys
import tempfile
from pathlib import Path

import numpy as np

import mne
from mne._fiff.meas_info import _dt_to_stamp

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

HERE = Path(__file__).resolve().parent
UTC = datetime.timezone.utc
JULIAN_DAY_OF_ORDINAL_0 = 1721425  # date.toordinal() + this = Julian day number

meas_date = datetime.datetime(2021, 3, 4, 5, 6, 7, 123456, tzinfo=UTC)
meas_secs, meas_usecs = (int(v) for v in _dt_to_stamp(meas_date))
fiff_id = dict(version=(1 << 16) | 3, machid=np.array([0x12345678, 0x0ABCDEF0], dtype=np.int32),
               secs=meas_secs - 3600, usecs=654321)

ch_names = ["EEG 001", "EEG 002", "EEG 003"]
info = mne.create_info(ch_names, 100.0, "eeg")
data = np.random.default_rng(7).standard_normal((len(ch_names), 100)) * 1e-5
raw = mne.io.RawArray(data, info, verbose=False)
montage = mne.channels.make_dig_montage(
    ch_pos=dict(zip(ch_names, [[0.05, 0.0, 0.05], [-0.05, 0.0, 0.05], [0.0, 0.05, 0.06]])),
    nasion=[0.0, 0.1, 0.0], lpa=[-0.08, 0.0, 0.0], rpa=[0.08, 0.0, 0.0], coord_frame="head")
raw.set_montage(montage)
raw.set_meas_date(meas_date)
raw.set_annotations(mne.Annotations([0.1], [0.2], ["blink"], orig_time=meas_date))
with raw.info._unlock():
    raw.info["file_id"] = dict(fiff_id)
    raw.info["meas_id"] = dict(fiff_id)
    raw.info["experimenter"] = "Dr. Alice Example"
    raw.info["description"] = "Session of Jane Q. Doe"
    raw.info["proj_id"] = 42
    raw.info["proj_name"] = "Secret project"
    raw.info["utc_offset"] = "+01:00"
    raw.info["subject_info"] = dict(id=7, his_id="HIS-12345", last_name="Doe", first_name="Jane",
                                    middle_name="Quinn", birthday=datetime.date(1985, 6, 7), sex=2, hand=2,
                                    weight=61.5, height=172.0)
    raw.info["device_info"] = dict(type="TRIUX", model="neo", serial="SN-0815", site="Example Hospital")
    raw.info["helium_info"] = dict(he_level_raw=80.5, helium_level=79.0, orig_file_guid="0123-abcd",
                                   meas_date=datetime.datetime(2021, 3, 4, 4, 0, 0, tzinfo=UTC))
fname = HERE / "phi_raw.fif"
raw.save(fname, overwrite=True, fmt="single", verbose=False)


def stamp(dt):
    return None if dt is None else [int(v) for v in _dt_to_stamp(dt)]


def fiff_id_fields(value):
    if value is None:
        return None
    return dict(version=int(value["version"]), machid=[int(v) for v in value["machid"]],
                secs=int(value["secs"]), usecs=int(value["usecs"]))


def fields(path):
    info = mne.io.read_raw_fif(path, verbose=False).info
    subject = dict(info.get("subject_info") or {})
    if "birthday" in subject:
        subject["birthday"] = subject["birthday"].toordinal() + JULIAN_DAY_OF_ORDINAL_0
    subject = {key: (float(v) if isinstance(v, float) else v) for key, v in subject.items()}
    helium = dict(info.get("helium_info") or {})
    if "meas_date" in helium:
        helium["meas_date"] = stamp(helium["meas_date"])
    helium = {key: (float(v) if isinstance(v, (float, np.floating)) else v) for key, v in helium.items()}
    return dict(meas_date=stamp(info["meas_date"]), file_id=fiff_id_fields(info.get("file_id")),
                meas_id=fiff_id_fields(info.get("meas_id")), experimenter=info["experimenter"],
                description=info["description"], proj_id=info["proj_id"], proj_name=info["proj_name"],
                utc_offset=info["utc_offset"], subject_info=subject, device_info=dict(info["device_info"]),
                helium_info=helium, dig=[[float(c) for c in d["r"]] for d in info["dig"]])


oracle = dict(input=fields(fname))
with tempfile.TemporaryDirectory() as tmp:
    for case, kwargs in (("default", {}), ("daysback", dict(daysback=35))):
        anonymized = mne.io.read_raw_fif(fname, verbose=False).anonymize(**kwargs, verbose=False)
        out = Path(tmp) / f"{case}_raw.fif"
        anonymized.save(out, verbose=False)
        oracle[case] = fields(out)
oracle["daysback"]["days"] = 35
(HERE / "anonymize_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")
