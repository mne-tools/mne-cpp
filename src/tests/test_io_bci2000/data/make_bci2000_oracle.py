#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of mne.io.read_raw_bci2k.

The recording is the BCI2000 test file of the MNE testing data (BCI2k/bci2k_test.dat, made with BCI2000's
SignalGenerator, CC0 1.0): its header and its first 2048 frames are written to bci2k_short.dat (a BCI2000 file is its
header and whole frames, so the shorter file is a valid recording).

bci2000_oracle.json holds what mne.io.read_raw_bci2k(bci2k_short.dat, preload=True) gives: the channels and their
types, the sampling frequency, the samples, every EEG value of the first 64 samples and of every 17th sample, the sums
of the EEG channels and the runs of the stimulus channel STI 014 (decoded from the StimulusCode state), and the
SourceChGain and SourceChOffset parameters of the file.

A second, synthetic file (bci2k_synthetic.dat, written here) has 3 float32 channels named Fz, Cz and Pz with gains of
0.5 muV, 2 (muV) and 1 mV and offsets of 0, 10 and -5 A/D units, 500 Hz, and a StimulusCode state of 16 bits from bit 3
of the first state byte (so it spans three bytes) between two other states; synthetic holds MNE-Python's samples of it.

MNE-Python 1.13.2 returns the EEG in A/D units as if they were volts: it does not apply SourceChGain (here 0.1 muV per
A/D unit) or SourceChOffset. MNE-CPP returns volts, (value - offset) * gain; the test compares MNE-CPP with MNE-Python's
values converted with the file's gain and offset.

Run from this directory with the pinned reference environment and the MNE testing data in ~/mne_data:
python make_bci2000_oracle.py
"""

import json
import re
import sys
from pathlib import Path

import numpy as np

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
SOURCE = Path(mne.datasets.testing.data_path(download=False)) / "BCI2k" / "bci2k_test.dat"
FRAMES = 2048
STEP = 17


def parameter(header, name):
    match = re.search(rf"\b{name}=\s*([^\r\n]*?)\s*(//|$)", header, flags=re.MULTILINE)
    return match.group(1).split() if match else None


def synthetic():
    """A BCI2000 file in closed form: three float32 channels and states that cross byte boundaries."""
    n_samples = 300
    states = "Running 1 0 0 0\nStimulusCode 16 0 0 3\nSourceTime 16 0 2 3\n"
    params = (
        "Source:Signal%20Properties int SourceCh= 3 // number of channels\n"
        "Source:Signal%20Properties int SamplingRate= 500.0Hz // sampling rate\n"
        "Source:Signal%20Properties list ChannelNames= 3 Fz Cz Pz // channel names\n"
        "Source:Signal%20Properties list SourceChOffset= 3 0 10 -5 // offsets in A/D units\n"
        "Source:Signal%20Properties list SourceChGain= 3 0.5muV 2 1mV // gains\n"
    )
    body = "[ State Vector Definition ] \n" + states + "[ Parameter Definition ] \n" + params + "\n"
    length = 0
    for _ in range(3):
        first = f"BCI2000V= 1.1 HeaderLen= {length} SourceCh= 3 StatevectorLen= 4 DataFormat= float32\n"
        length = len(first) + len(body)
    header = (first + body).encode()
    assert len(header) == length
    i = np.arange(n_samples)
    signal = np.vstack([np.sin(i / 7.0) * 100 + 3, np.cos(i / 11.0) * 50 + 10, (i % 13) - 5.0]).astype("<f4")
    code = ((i // 25) * 4099) % 65536
    running = (i > 10).astype(np.uint32)
    time = (i * 37) % 65536
    bits = running | (code.astype(np.uint32) << 3) | (time.astype(np.uint32) << (2 * 8 + 3))
    frames = bytearray()
    for k in range(n_samples):
        frames += signal[:, k].tobytes() + int(bits[k]).to_bytes(4, "little")
    (HERE / "bci2k_synthetic.dat").write_bytes(header + bytes(frames))
    raw = mne.io.read_raw_bci2k(HERE / "bci2k_synthetic.dat", preload=True)
    return dict(
        file="bci2k_synthetic.dat",
        ch_names=raw.ch_names,
        sfreq=float(raw.info["sfreq"]),
        n_times=int(raw.n_times),
        data=raw.get_data().tolist(),
        stimulus_code=code.tolist(),
    )


def main():
    content = SOURCE.read_bytes()
    first = content.split(b"\n", 1)[0].decode()
    fields = dict(re.findall(r"(\w+)\s*=\s*(\S+)", first))
    header_len = int(fields["HeaderLen"])
    n_channels = int(fields["SourceCh"])
    frame = n_channels * 2 + int(fields["StatevectorLen"])  # int16 samples
    short = HERE / "bci2k_short.dat"
    short.write_bytes(content[: header_len + FRAMES * frame])

    raw = mne.io.read_raw_bci2k(short, preload=True)
    data = raw.get_data()
    eeg = mne.pick_types(raw.info, eeg=True)
    stim = raw.get_data(picks="STI 014")[0]
    changes = np.flatnonzero(np.diff(np.concatenate([[np.nan], stim])) != 0)
    runs = [[int(start), float(stim[start])] for start in changes]
    header = content[:header_len].decode("utf-8", errors="replace")
    oracle = dict(
        mne_version=mne.__version__,
        file=short.name,
        header_len=header_len,
        ch_names=raw.ch_names,
        ch_types=raw.get_channel_types(),
        sfreq=float(raw.info["sfreq"]),
        n_times=int(raw.n_times),
        first=data[eeg, :64].tolist(),
        step=STEP,
        every=data[eeg, ::STEP].tolist(),
        sums=data[eeg].sum(axis=1).tolist(),
        stim_runs=runs,
        source_ch_gain=parameter(header, "SourceChGain"),
        source_ch_offset=parameter(header, "SourceChOffset"),
        synthetic=synthetic(),
    )
    with open(HERE / "bci2000_oracle.json", "w") as out:
        json.dump(oracle, out)
        out.write("\n")
    print(raw.ch_names, raw.n_times, raw.info["sfreq"], len(runs), "stimulus runs", oracle["source_ch_gain"])


if __name__ == "__main__":
    main()
