#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python fixture of a custom EEG reference (test_dsp_eeg_reference).

Evoked responses of three EEG channels and a magnetometer, re-referenced to EEG E1 as MNE-Python does it, so that
info["custom_ref_applied"] is FIFFV_MNE_CUSTOM_REF_ON (tag FIFF_MNE_CUSTOM_REF, 3567):

    evoked.set_eeg_reference(["E1"])                 # custom_ref-ave.fif
    mne._fiff.proj._needs_eeg_average_ref_proj(info)  # False: a custom reference needs no projector
    evoked.set_eeg_reference(projection=True)        # adds the projector and clears custom_ref_applied

custom_reference.json holds what MNE-Python reports of the file and of it with the projector.

Run from this directory with the pinned reference environment: python make_custom_reference.py
"""

import json
import sys
from pathlib import Path

import numpy as np

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
from mne._fiff.proj import _needs_eeg_average_ref_proj  # noqa: E402

HERE = Path(__file__).resolve().parent


def main():
    info = mne.create_info(["E1", "E2", "E3", "M1"], 100.0, ["eeg", "eeg", "eeg", "mag"])
    data = np.array([[np.sin(t + k) * (k + 1) * 1e-6 for t in range(6)] for k in range(4)])
    evoked = mne.EvokedArray(data, info, tmin=0.0, nave=3, comment="custom")
    evoked.set_eeg_reference(["E1"], verbose=False)
    evoked.save(HERE / "custom_ref-ave.fif", overwrite=True, verbose=False)
    read = mne.read_evokeds(HERE / "custom_ref-ave.fif", condition=0, proj=False, verbose=False)
    projected = read.copy().set_eeg_reference(projection=True, verbose=False)
    oracle = {"generator": "make_custom_reference.py", "mne": mne.__version__,
              "custom_ref_applied": int(read.info["custom_ref_applied"]),
              "needs_eeg_average_ref_proj": bool(_needs_eeg_average_ref_proj(read.info)),
              "with_projector": {"custom_ref_applied": int(projected.info["custom_ref_applied"]),
                                 "needs_eeg_average_ref_proj": bool(_needs_eeg_average_ref_proj(projected.info)),
                                 "projectors": [p["desc"] for p in projected.info["projs"]]},
              "E2": [float(f"{v:.9g}") for v in read.data[1]]}
    (HERE / "custom_reference.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")
    print(json.dumps(oracle, indent=1))


if __name__ == "__main__":
    main()
