#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of the running covariance of MNE Scan (test_engine_covariance_stream_python).

CovarianceStream accumulates the covariance of the MEG and EEG channels of a stream block by block. Over every sample
of a segment (no forgetting) it must give what MNE-Python computes from the same samples:
mne.compute_raw_covariance(raw, tmin, tmax, method="empirical", reject=None) of the MEG and EEG channels (bad ones
included, in the order of the measurement info), which equals numpy.cov of the samples: each channel's mean removed,
divided by the number of samples minus one, no projector applied (the projectors of the measurement info are carried
in the covariance, as cov["projs"]), gradiometers (T/m), magnetometers (T) and EEG (V) in one matrix.

The oracle holds the first SAMPLES samples of sample_audvis_raw.fif (from its first sample), nfree, the channel names,
the variance of every channel and the full covariance of every 8th channel, which mixes the three channel types.

Run from this directory with the pinned reference environment and the MNE sample data in
resources/data/MNE-sample-data: python make_covariance_oracle.py
"""

import json
import sys
from pathlib import Path

import numpy as np

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
SAMPLE = Path(__file__).resolve().parents[4] / "resources" / "data" / "MNE-sample-data"
SAMPLES = 12000  # 20 s at 600.615 Hz: 100 of MNE-Python's chunks of 120 samples (tstep), 120 blocks of 100 samples
STEP = 8


def number(v):
    return float(f"{float(v):.17g}")


raw = mne.io.read_raw_fif(SAMPLE / "MEG" / "sample" / "sample_audvis_raw.fif")
picks = mne.pick_types(raw.info, meg=True, eeg=True, exclude=[])
names = [raw.ch_names[p] for p in picks]
sfreq = raw.info["sfreq"]
cov = mne.compute_raw_covariance(raw, tmin=0, tmax=SAMPLES / sfreq, tstep=120 / sfreq, picks=picks, method="empirical", reject=None)
assert cov.ch_names == names
data = raw.get_data(picks=picks, start=0, stop=SAMPLES)
reference = np.cov(data)
assert np.abs(cov.data - reference).max() <= 1e-12 * np.abs(reference).max(), "compute_raw_covariance is numpy.cov of the samples"
assert cov["nfree"] == SAMPLES - 1, cov["nfree"]

every = list(range(0, len(names), STEP))
types = raw.info.get_channel_types(picks=picks)
oracle = {
    "mne_version": mne.__version__,
    "file": "MNE-sample-data/MEG/sample/sample_audvis_raw.fif",
    "samples": SAMPLES,
    "nfree": int(cov["nfree"]),
    "names": names,
    "types": types,
    "projectors": [p["desc"] for p in cov["projs"]],
    "variances": [number(v) for v in np.diag(cov.data)],
    "subset_step": STEP,
    "subset": [number(v) for v in cov.data[np.ix_(every, every)].ravel(order="F")],
}
(HERE / "covariance_oracle.json").write_text(json.dumps(oracle, indent=0) + "\n", encoding="utf-8")
for t in ("grad", "mag", "eeg"):
    m = [i for i, k in enumerate(types) if k == t]
    print(t, len(m), "median variance %.4g" % np.median(np.diag(cov.data)[m]))
print("nfree", cov["nfree"], "projectors", oracle["projectors"])
