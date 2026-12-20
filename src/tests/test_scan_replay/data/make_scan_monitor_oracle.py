#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of the MNE Scan workflow scenario src/tests/workflows/mne-scan/setup-and-monitor.

scan_monitor_oracle.json holds what MNE-Python reads from sample_audvis_raw.fif, which the auditory setup of MNE Scan
(mna_scan_auditory.mna) replays:

channels
    the number of channels, the sampling rate, the name and the location (loc, 12 values in the device frame) of
    the first channel, and the index and name of each bad channel, as raw.info gives them.
covariance
    the channels of the running covariance: len(mne.pick_types(raw.info, meg=True, eeg=True, exclude=[])), the MEG
    and EEG channels with the bad ones, as the covariance node keeps every data channel.

Run from this directory with the pinned reference environment and the MNE sample data in
resources/data/MNE-sample-data: python make_scan_monitor_oracle.py
"""

import json
import sys
from pathlib import Path

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

HERE = Path(__file__).resolve().parent
RAW = HERE.parents[3] / "resources" / "data" / "MNE-sample-data" / "MEG" / "sample" / "sample_audvis_raw.fif"


def number(value) -> float:
    """@return @p value to 12 significant digits, more than the scenario compares."""
    return float(f"{value:.12g}")


def main() -> int:
    require_reference()
    if not RAW.exists():
        print(f"{RAW} is not there", file=sys.stderr)
        return 1
    mne.set_log_level("WARNING")
    info = mne.io.read_info(RAW)
    first = info["chs"][0]
    oracle = {"mne_version": mne.__version__, "raw": "MNE-sample-data/MEG/sample/sample_audvis_raw.fif",
              "channels": {"count": len(info["ch_names"]), "sfreq": number(info["sfreq"]), "first": {"name": first["ch_name"], "loc": [number(v) for v in first["loc"]]},
                           "bads": [{"index": info["ch_names"].index(name), "name": name} for name in info["bads"]]},
              "covariance": {"channels": len(mne.pick_types(info, meg=True, eeg=True, exclude=[]))}}
    (HERE / "scan_monitor_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n")
    print(f"wrote {HERE / 'scan_monitor_oracle.json'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
