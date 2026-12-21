#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of the MNE Anonymize workflow scenario (src/tests/workflows/mne-anonymize/anonymize-files).

anonymize_workflow_oracle.json holds, for each file of the scenario, the personal information MNE-Python reads from
it ("input"), what ``Raw.anonymize()`` (``mne.io.anonymize_info``, the defaults of MNE Anonymize) leaves of it
("default") and what ``Raw.anonymize(daysback=140)`` leaves of it ("anonymized"), each as the text MNE Anonymize
shows for the field of the same id (anonymize.fields):

measurement.date, measurement.other_dates
    info["meas_date"] and the helium info's meas_date, "YYYY-MM-DD HH:MM:SS UTC" (whole seconds);
measurement.utc_offset
    info["utc_offset"];
measurement.description, measurement.experimenter, subject.*, project.*, device.serial, device.site, device.helium_guid
    the texts and numbers, sex and handedness as "unknown", "male", "female" ("right", "left", "ambidextrous"), the
    birthday "YYYY-MM-DD".

A field of the input that MNE-Python removes (the handedness, the UTC offset) is "removed", as MNE Anonymize shows it.

140 days back from the measurement dates of both files (2021-03-04 and 2002-12-03) cross a change of the clocks in
Central Europe, where the scenario runs MNE Anonymize: the dates are MNE-Python's, which shifts in UTC.

Files: phi_raw.fif next to this script (every piece of personal information MNE-Python stores, see
make_anonymize_oracle.py) and resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif.

Run from this directory with the pinned reference environment: python make_anonymize_workflow_oracle.py
"""

import datetime
import json
import sys
from pathlib import Path

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

HERE = Path(__file__).resolve().parent
FILES = {"phi": HERE / "phi_raw.fif",
         "sample": HERE.parents[3] / "resources" / "data" / "MNE-sample-data" / "MEG" / "sample" / "sample_audvis_raw.fif"}
DAYSBACK = 140
SEX = {0: "unknown", 1: "male", 2: "female"}
HAND = {0: "unknown", 1: "right", 2: "left", 3: "ambidextrous"}


def utc(date) -> str:
    return date.astimezone(datetime.timezone.utc).strftime("%Y-%m-%d %H:%M:%S UTC")


def number(value) -> str:
    """@return @p value as MNE Anonymize shows a float, like printf's %g."""
    return f"{float(value):g}"


def fields(info) -> dict:
    """@return The fields of @p info as MNE Anonymize shows them, by field id."""
    shown = {"measurement.date": utc(info["meas_date"]) if info["meas_date"] else None,
             "measurement.utc_offset": info.get("utc_offset"),
             "measurement.description": info.get("description"),
             "measurement.experimenter": info.get("experimenter")}
    helium = info.get("helium_info") or {}
    if helium.get("meas_date") is not None:
        shown["measurement.other_dates"] = utc(helium["meas_date"])
    if helium.get("orig_file_guid") is not None:
        shown["device.helium_guid"] = helium["orig_file_guid"]
    subject = info.get("subject_info") or {}
    for key in ("id", "his_id", "first_name", "middle_name", "last_name"):
        if key in subject:
            shown[f"subject.{key}"] = str(subject[key])
    if "birthday" in subject:
        shown["subject.birthday"] = subject["birthday"].strftime("%Y-%m-%d")
    if "sex" in subject:
        shown["subject.sex"] = SEX[int(subject["sex"])]
    shown["subject.hand"] = HAND[int(subject["hand"])] if "hand" in subject else None
    for key in ("weight", "height"):
        if key in subject:
            shown[f"subject.{key}"] = number(subject[key])
    if info.get("proj_id") is not None:
        shown["project.id"] = str(int(info["proj_id"]))
    if info.get("proj_name") is not None:
        shown["project.name"] = info["proj_name"]
    device = info.get("device_info") or {}
    for key in ("serial", "site"):
        if key in device:
            shown[f"device.{key}"] = device[key]
    return shown


def main() -> int:
    require_reference()
    mne.set_log_level("WARNING")
    oracle = {"mne_version": mne.__version__, "daysback": DAYSBACK}
    for name, path in FILES.items():
        if not path.exists():
            print(f"{path} is not there", file=sys.stderr)
            return 1
        raw = mne.io.read_raw_fif(path)
        given = fields(raw.info)
        oracle[name] = {"input": given}
        for case, daysback in (("default", None), ("anonymized", DAYSBACK)):
            left = fields(raw.copy().anonymize(daysback=daysback).info)
            # Fields of the input MNE-Python removes; fields it adds are not in the file MNE Anonymize writes
            oracle[name][case] = {key: ("removed" if left.get(key) is None else left[key]) if given.get(key) is not None else None for key in given}
    (HERE / "anonymize_workflow_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")
    print(f"wrote {HERE / 'anonymize_workflow_oracle.json'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
