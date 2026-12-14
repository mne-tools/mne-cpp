#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-BIDS oracle of mne_bids.read_participants.

participants.tsv (written here, with a byte order mark) has the columns participant_id, age, sex, hand, height,
weight, acq_time and group and rows with n/a, an age of 89+, numbers with spaces and exponents, an infinite weight,
acquisition times in UTC (Z) and with offsets, the same participant_id twice (the first row counts) and a subject
written with and without sub- (the one with sub- counts). participants_oracle.json holds what
mne_bids.read_participants returns: per subject, per column None, a float, the acquisition time in UTC (ISO 8601) or
the text.

Run from this directory with the pinned reference environment (MNE-BIDS 0.21.0): python make_participants_oracle.py
"""

import json
import sys
from datetime import datetime
from pathlib import Path

import mne
import mne_bids

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

HERE = Path(__file__).resolve().parent
ROWS = [
    ["participant_id", "age", "sex", "hand", "height", "weight", "acq_time", "group"],
    ["sub-01", "25", "M", "R", "1.80", "75.5", "2021-03-04T05:06:07Z", "control"],
    ["sub-02", "89+", "F", "L", "n/a", "60", "2021-03-04T05:06:07.123456+02:00", "patient"],
    ["03", "n/a", "n/a", "n/a", "1.7e0", "inf", "n/a", "x"],
    ["sub-03", " 30 ", "M", "A", "1.65", "70", "2020-12-31 23:59:59-05:30", "y"],
    ["sub-01", "99", "F", "L", "2.0", "80", "2022-01-01T00:00:00Z", "duplicate"],
    ["sub-04", "4e1", "n/a", "R", "-1.5", "nan", "2019-07-01T12:00Z", "n/a"],
]


def value(v):
    if isinstance(v, datetime):
        return {"utc": v.strftime("%Y-%m-%dT%H:%M:%S.%f")}
    return v


def main():
    tsv = HERE / "participants.tsv"
    tsv.write_bytes(b"\xef\xbb\xbf" + "".join("\t".join(row) + "\n" for row in ROWS).encode())
    participants = mne_bids.read_participants(tsv)
    oracle = dict(
        mne_version=mne.__version__,
        mne_bids_version=mne_bids.__version__,
        participants={sub: {col: value(v) for col, v in row.items()} for sub, row in participants.items()},
    )
    with open(HERE / "participants_oracle.json", "w") as out:
        json.dump(oracle, out, indent=1)
        out.write("\n")
    print(list(participants))


if __name__ == "__main__":
    main()
