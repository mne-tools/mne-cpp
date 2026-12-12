#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the fields MNE Analyze shows of the sample data, as mne.make_field_map gives them, for test_analyze_view.

The left auditory responses of sample_audvis-ave.fif (condition 0, no baseline, the projectors applied, as MNE Analyze
reads them) at the sample nearest 0.1 s, mapped with the head to MRI transform sample_audvis_raw-trans.fif,
origin="auto" and mode="accurate" (the Legendre series summed in full, as mne::FieldMap does; MNE-Python's default
mode="fast" interpolates a table and differs from it by up to 0.6 of the largest MEG value at the edge of the helmet)
onto the surfaces mne.make_field_map takes: the EEG field and the MEG field with meg_surf="head" onto
the head of mne.get_head_surf("sample") (the head of sample-5120-5120-5120-bem.fif, 2562 vertices), the MEG field with
meg_surf="helmet" onto the helmet of get_meg_helmet_surf (306m moved to MRI coordinates with the device to head and
the head to MRI transform, stored with the values so the test can check it maps onto the same vertices in the same
place).

Run from this directory with the MNE sample data in ../../../../resources/data: python3 make_field_oracle.py
"""

import json
import sys
from pathlib import Path

import numpy as np

import mne

HERE = Path(__file__).resolve().parent
DATA = HERE.parents[3] / "resources" / "data" / "MNE-sample-data"
sys.path.insert(0, str(HERE.parents[3] / "scripts" / "parity"))
from reference import check_reference  # noqa: E402

errors, notes = check_reference()
for line in errors + notes:
    print(f"note: {line}")

mne.set_log_level("error")
evoked = mne.read_evokeds(DATA / "MEG" / "sample" / "sample_audvis-ave.fif", condition=0, baseline=None, proj=True)
trans = DATA / "MEG" / "sample" / "sample_audvis_raw-trans.fif"
sample = int(np.argmin(np.abs(evoked.times - 0.1)))


def field(ch_type, meg_surf="helmet"):
    surf_map = mne.make_field_map(evoked, trans=trans, subject="sample", subjects_dir=DATA / "subjects", ch_type=ch_type, meg_surf=meg_surf,
                                  origin="auto", mode="accurate", n_jobs=1)[0]
    data = evoked.copy().pick(surf_map["ch_names"]).data[:, sample]
    return surf_map, surf_map["data"] @ data


eeg_map, eeg = field("eeg")
meg_head_map, meg_head = field("meg", "head")
helmet_map, helmet = field("meg", "helmet")

oracle = {
    "generator": "make_field_oracle.py",
    "mne": mne.__version__,
    "condition": evoked.comment,
    "sample": sample,
    "time": float(evoked.times[sample]),
    "eeg_channels": len(eeg_map["ch_names"]),
    "meg_channels": len(helmet_map["ch_names"]),
    "head_vertices": int(eeg_map["surf"]["rr"].shape[0]),
    "eeg_on_head": [float(f"{v:.7g}") for v in eeg],
    "meg_on_head": [float(f"{v:.7g}") for v in meg_head],
    "helmet_frame": int(helmet_map["surf"]["coord_frame"]),
    "helmet_rr_mri": [[float(f"{c:.6g}") for c in row] for row in helmet_map["surf"]["rr"]],
    "meg_on_helmet": [float(f"{v:.7g}") for v in helmet],
}
(HERE / "field_oracle.json").write_text(json.dumps(oracle, separators=(",", ":")) + "\n", encoding="utf-8")
print(f"wrote field_oracle.json: t = {oracle['time']:.4f} s, {oracle['head_vertices']} head and {len(helmet)} helmet vertices")
