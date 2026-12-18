#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write what MNE-Python reads from mne-cpp-test-data/EEG/test_reduced.edf, for test_io_edf_python.

test_reduced.edf has 140 signals: 126 at 512 Hz, 13 sampled lower (1 to 256 Hz, A1-A9, A11, A13, I8, Ergo-Right),
and the EDF+ annotation signal. mne.io.read_raw_edf(preload=True) makes 139 channels at 512 Hz (the lower ones
upsampled with mne.filter.resample), reads 5 annotations and sets the band to 0 Hz - Nyquist. data/edf_reduced.json
holds the channels, the band, the annotations and, per channel, samples at a few indices, the sum of |x| and of x^2.
"""

import json
import sys
from pathlib import Path

import numpy as np

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

mne.set_log_level("ERROR")
root = Path(__file__).resolve().parents[3]
raw = mne.io.read_raw_edf(root / "resources" / "data" / "mne-cpp-test-data" / "EEG" / "test_reduced.edf", preload=True)
data = raw.get_data()
indices = [0, 1, 2, 511, 512, 1000, 2047, 3071]
out = dict(
    sfreq=float(raw.info["sfreq"]),
    n_times=int(raw.n_times),
    highpass=float(raw.info["highpass"]),
    lowpass=float(raw.info["lowpass"]),
    ch_names=raw.ch_names,
    indices=indices,
    channels={name: dict(samples=[float(data[k, i]) for i in indices], abs_sum=float(np.abs(data[k]).sum()), square_sum=float((data[k] ** 2).sum()))
              for k, name in enumerate(raw.ch_names)},
    annotations=dict(onset=[float(x) for x in raw.annotations.onset], duration=[float(x) for x in raw.annotations.duration],
                     description=[str(x) for x in raw.annotations.description]),
)
target = Path(__file__).parent / "data" / "edf_reduced.json"
target.write_text(json.dumps(out, indent=1) + "\n")
print(len(raw.ch_names), raw.info["sfreq"], len(raw.annotations))
