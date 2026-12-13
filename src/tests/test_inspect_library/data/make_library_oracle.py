#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Writes library_oracle.json: what mne-bids reads of the BIDS dataset test_inspect_library writes.

The dataset is written by MNE-CPP's BIDS writer from the test data (three subjects, MEG of two systems cropped, EEG of
EDF and iEEG of BrainVision). Keep it with

    MNE_INSPECT_LIBRARY_DATASET=<folder> ctest -R '^test_inspect_library$'

and run this script in the pinned MNE-Python environment with mne-bids:

    ~/.mnecpp-agent/refenv/bin/python make_library_oracle.py <folder>

For each recording found by mne_bids.BIDSPath.match() it records what read_raw_bids() gives: sampling rate, channels
by type, bad channels, power line frequency, duration (raw.times[-1]), annotations (the rows of events.tsv) and
whether digitized points are present; and mne_bids.get_entity_vals() of subject, session, task and run.
"""

import json
import sys
from pathlib import Path

import mne
import mne_bids

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

DATA_EXTENSIONS = (".fif", ".edf", ".bdf", ".vhdr")


def main(root: Path) -> None:
    oracle = {
        "generator": "src/tests/test_inspect_library/data/make_library_oracle.py",
        "mne_python": mne.__version__,
        "mne_bids": mne_bids.__version__,
        "entities": {entity: sorted(mne_bids.get_entity_vals(root, entity)) for entity in ("subject", "session", "task", "run")},
        "recordings": {},
    }
    paths = mne_bids.BIDSPath(root=root).match()
    for path in paths:
        if path.suffix not in ("meg", "eeg", "ieeg") or path.extension not in DATA_EXTENSIONS:
            continue
        extra = {"allow_maxshield": True} if path.extension == ".fif" else {}
        raw = mne_bids.read_raw_bids(path, extra_params=extra, verbose="error")
        info = raw.info
        types = {}
        for kind in raw.get_channel_types():
            types[kind] = types.get(kind, 0) + 1
        oracle["recordings"][path.fpath.relative_to(root).as_posix()] = {
            "subject": path.subject,
            "session": path.session,
            "task": path.task,
            "run": path.run,
            "datatype": path.datatype,
            "sfreq": float(info["sfreq"]),
            "nchan": int(info["nchan"]),
            "channel_types": types,
            "bads": list(info["bads"]),
            "line_freq": None if info["line_freq"] is None else float(info["line_freq"]),
            "duration": float(raw.times[-1]),
            "events": len(raw.annotations),
            "digitized": bool(info["dig"]),
        }
    out = Path(__file__).with_name("library_oracle.json")
    out.write_text(json.dumps(oracle, indent=1, sort_keys=True) + "\n", encoding="utf-8")
    print(f"wrote {out} with {len(oracle['recordings'])} recordings")


if __name__ == "__main__":
    require_reference()
    mne.set_log_level("error")
    main(Path(sys.argv[1]).resolve())
