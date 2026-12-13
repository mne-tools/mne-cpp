#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Print the expected values of test_inv_raw_data_python.

The data come from mne-python on sample_audvis_trunc_raw.fif. The filtered reads are compared with a numpy port of
MNE-C's overlap-add filter (mne_apply_filter.c, mne_raw_routines.c): 4096-sample blocks with 2048-sample zero tapers
starting 2048 samples before the first sample, the first sample's value removed, rfft * cos^2-edged response (lowpass
40 Hz, width 5 Hz, highpass 0 or 1 Hz with 3 bins), stim channels unfiltered, the last sample repeated past the end and
the blocks overlap-added.

Run from the repository root with the pinned reference environment:
    python src/tests/test_inv_raw_data_python/reference_values.py
"""

import math
import sys
from pathlib import Path

import numpy as np

import mne
from mne._fiff.proj import make_projector

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

raw = mne.io.read_raw_fif(ROOT / "resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif", preload=True)
d = raw.get_data()
picks = [raw.ch_names.index(n) for n in ("MEG 0113", "MEG 0112", "MEG 0111", "EEG 001", "STI 014", "EOG 061")]
types = raw.get_channel_types()
SEGMENTS = ((0, 5), (2990, 25), (6000, 7))

print("picksSegments: abs sum, EEG 001 first, EOG 061 last")
for s0, n in SEGMENTS:
    seg = d[picks, s0:s0 + n]
    print(s0, n, repr(np.abs(seg).sum()), repr(seg[3, 0]), repr(seg[5, n - 1]))

projector = make_projector(raw.info["projs"], raw.ch_names, bads=[])[0]
projected = projector @ d[:, 2990:3015]
seg = projected[picks]
print("projectsSegment: abs sum, MEG 0111 first, EEG 001 first, abs sum of all channels")
print(repr(np.abs(seg).sum()), repr(seg[2, 0]), repr(seg[3, 0]), repr(np.abs(projected).sum()))

SIZE, TAPER = 4096, 2048
NS = SIZE + 2 * TAPER
sfreq = float(np.float32(raw.info["sfreq"]))
data = d.astype(np.float32).astype(np.float64)  # the reader holds single precision samples


def response(highpass, lowpass=40.0, lowpass_width=5.0):
    rs = NS // 2 + 1
    resp = np.ones(rs)
    hps = int(((rs - 1) * highpass) / (0.5 * sfreq))
    lps = int(((rs - 1) * lowpass) / (0.5 * sfreq))
    lpw = (int(((rs - 1) * lowpass_width) / (0.5 * sfreq)) + 1) // 2
    hpw = 3
    if hps > hpw + 1:
        resp[: hps - hpw + 1] = 0.0
        for k, s in zip(range(-hpw + 1, hpw), range(hps - hpw + 1, hps + hpw)):
            resp[s] *= math.cos(math.pi / 4 * (k / hpw + 3.0)) ** 2
    s = lps - lpw + 1
    for k in range(-lpw + 1, lpw):
        resp[s] *= math.cos(math.pi / 4 * (k / lpw + 1.0)) ** 2
        s += 1
    resp[s:] = 0.0
    return resp


def filtered(highpass, first, ns):
    nsamp = data.shape[1]
    resp = response(highpass)
    out = np.zeros((len(picks), ns))
    for start in range(-TAPER, nsamp, SIZE):
        if start + NS <= first or start >= first + ns:
            continue
        idx = np.arange(start + TAPER, start + TAPER + SIZE)
        for row, c in enumerate(picks):
            block = np.zeros(NS)
            block[TAPER:TAPER + SIZE] = np.where(idx < 0, 0.0, data[c, np.clip(idx, 0, nsamp - 1)])
            if types[c] != "stim":
                block[TAPER:TAPER + SIZE] -= data[c, 0]
                block = np.fft.irfft(np.fft.rfft(block) * resp, NS)
            for s in range(ns):
                if 0 <= first + s - start < NS:
                    out[row, s] += block[first + s - start]
    return out


print("filtersSegments: highpass, offset, ns, abs sum without the stim channel, EEG 001 first, EOG 061 last")
for highpass in (0.0, 1.0):
    for s0, n in SEGMENTS:
        o = filtered(highpass, s0, n)
        print(highpass, s0, n, repr(np.abs(o[[0, 1, 2, 3, 5]]).sum()), repr(o[3, 0]), repr(o[5, n - 1]))
