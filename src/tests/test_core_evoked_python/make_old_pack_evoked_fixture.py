#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the old-pack evoked fixture for test_core_evoked_python.

The Elekta (Neuromag) averager stores one FIFF_EPOCH tag per channel in
Neuromag's 16-bit packing, FIFFT_OLD_PACK (type 23): the offset and the scale
as big-endian floats, then one short per sample, the value being
offset + scale * short (MNE-Python's _read_old_pack). MNE-Testing-data's
misc/test_elekta-ave.fif is such a file; MNE Inspect crashed on it (IN-001).
This fixture has the same layout on four channels: the measurement info with
calibrations 0.5 ... 3.5, two data sets, each with first and last sample, a
comment and an aspect with nave and one old-pack tag per channel. The values
printed at the end are the oracle the test asserts (mne.read_evokeds).
"""

import sys
from pathlib import Path

import mne
import numpy as np
from mne._fiff.constants import FIFF
from mne._fiff.meas_info import write_meas_info
from mne._fiff.write import (
    end_block,
    start_and_end_file,
    start_block,
    write_id,
    write_int,
    write_string,
)

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()


def write_old_pack(fid, kind, offset, scale, shorts):
    """Write a FIFF_EPOCH tag of type FIFFT_OLD_PACK."""
    payload = np.array([offset, scale], ">f4").tobytes() + np.asarray(shorts, ">i2").tobytes()
    fid.write(np.array([kind, FIFF.FIFFT_OLD_PACK, len(payload), FIFF.FIFFV_NEXT_SEQ], ">i4").tobytes())
    fid.write(payload)


out = Path(__file__).parent / "data" / "old_pack-ave.fif"
info = mne.create_info(["MEG 0111", "MEG 0112", "MEG 0113", "EEG 001"], 1000.0, ["mag", "grad", "grad", "eeg"])
with info._unlock():
    for k, ch in enumerate(info["chs"]):
        ch["cal"] = 0.5 + k
first, last = -5, 14
rng = np.random.default_rng(7)

with start_and_end_file(out) as fid:
    start_block(fid, FIFF.FIFFB_MEAS)
    write_id(fid, FIFF.FIFF_BLOCK_ID)
    write_meas_info(fid, info)
    start_block(fid, FIFF.FIFFB_PROCESSED_DATA)
    for comment, nave in (("Event 1 (simple)", 26), ("Test event 3", 17)):
        start_block(fid, FIFF.FIFFB_EVOKED)
        write_int(fid, FIFF.FIFF_FIRST_SAMPLE, first)
        write_int(fid, FIFF.FIFF_LAST_SAMPLE, last)
        write_string(fid, FIFF.FIFF_COMMENT, comment)
        start_block(fid, FIFF.FIFFB_ASPECT)
        write_int(fid, FIFF.FIFF_ASPECT_KIND, FIFF.FIFFV_ASPECT_AVERAGE)
        write_int(fid, FIFF.FIFF_NAVE, nave)
        for _ in info["ch_names"]:
            shorts = rng.integers(-32768, 32767, last - first + 1)
            write_old_pack(fid, FIFF.FIFF_EPOCH, float(rng.normal()), float(rng.uniform(1e-4, 1e-2)), shorts)
        end_block(fid, FIFF.FIFFB_ASPECT)
        end_block(fid, FIFF.FIFFB_EVOKED)
    end_block(fid, FIFF.FIFFB_PROCESSED_DATA)
    end_block(fid, FIFF.FIFFB_MEAS)

for ev in mne.read_evokeds(out, baseline=None, proj=False, verbose=False):
    print(repr(ev.comment), ev.nave, ev.kind, ev.data.shape, repr(float(ev.times[0])))
    print(repr(float(ev.data[0, 0])), repr(float(ev.data[3, 19])), repr(float(np.abs(ev.data).sum())))
