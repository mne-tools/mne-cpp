#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of info["meas_id"] and info["file_id"] (InfoId in MNE-CPP).

Reads three files of the MNE-CPP test data with MNE-Python and keeps the version, machine ID and creation time of
their measurement and file identifiers:

- sample_audvis_trunc_raw.fif (read_raw_fif): both identifiers equal;
- sample_audvis-ave.fif (read_evokeds, condition 0): the identifiers differ in their microseconds;
- test_hpiFit_raw.fif (read_raw_fif): identifiers of other versions and machines, the file identifier with
  secs 0 and usecs 2**31 - 1.

info_id_oracle.json is read by test_core_info. Run from this directory with the pinned reference environment and
the MNE-CPP test data in resources/data/mne-cpp-test-data: python make_info_id_oracle.py
"""

import json
import sys
from pathlib import Path

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
SAMPLE = Path(__file__).resolve().parents[4] / "resources" / "data" / "mne-cpp-test-data" / "MEG" / "sample"


def identifier(value):
    if value is None:
        return None
    return {"version": int(value["version"]), "machid": [int(m) for m in value["machid"]],
            "secs": int(value["secs"]), "usecs": int(value["usecs"])}


def main():
    infos = {
        "sample_audvis_trunc_raw.fif": mne.io.read_raw_fif(SAMPLE / "sample_audvis_trunc_raw.fif").info,
        "sample_audvis-ave.fif": mne.read_evokeds(SAMPLE / "sample_audvis-ave.fif", condition=0).info,
        "test_hpiFit_raw.fif": mne.io.read_raw_fif(SAMPLE / "test_hpiFit_raw.fif").info,
    }
    oracle = {
        "generator": "make_info_id_oracle.py",
        "mne": mne.__version__,
        "files": {name: {"meas_id": identifier(info["meas_id"]), "file_id": identifier(info["file_id"])}
                  for name, info in infos.items()},
    }
    (HERE / "info_id_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
