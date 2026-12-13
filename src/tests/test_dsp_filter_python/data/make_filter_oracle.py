#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of filtering and resampling on the MNE sample data (test_dsp_filter_python).

The data are the first 20 s of sample_audvis_raw.fif, the channels PICKS (two gradiometers, a magnetometer, an EEG
and the EOG channel). filter_oracle.json holds

create_filter
    the FIR kernels of mne.filter.create_filter(None, sfreq, l_freq, h_freq) with the defaults (firwin, Hamming,
    "auto" length and transition bands) for a low-pass, a high-pass, a band-pass and a band-stop;
notch_filter
    mne.filter.notch_filter(x, sfreq, [60, 120, 180, 240]) (FIR defaults);
iir
    for a Butterworth low-pass, high-pass and band-pass of order 4 (iir_params=dict(order=4, ftype="butter",
    output="sos")): the second-order sections of create_filter, construct_iir_filter's padlen
    (estimate_ringing_samples), the magnitude and phase of the response at FREQS, and
    mne.filter.filter_data(x, sfreq, l_freq, h_freq, method="iir", iir_params) (zero phase, sosfiltfilt with
    "reflect_limited" padding);
resample
    mne.filter.resample(x, up, down) (method "fft") and with method "polyphase", and raw.resample(100) with the
    events of the stimulus channel (resampled with it) and the steps of the resampled stimulus channel;
detrend
    mne.filter.detrend(x, order) for orders 0 and 1;
savgol
    raw.savgol_filter(20) (scipy.signal.savgol_filter, polyorder 5);
hilbert
    raw.apply_hilbert() and raw.apply_hilbert(envelope=True) (n_fft "auto"; the data channels, so not the EOG channel).

Of every filtered array, per row: the sum, the sum of squares and every STRIDE-th sample.

Run from this directory with the pinned reference environment and the MNE sample data in
resources/data/MNE-sample-data: python make_filter_oracle.py
"""

import json
import sys
from pathlib import Path

import numpy as np
from scipy import signal

import mne
from mne.filter import (
    construct_iir_filter,
    create_filter,
    detrend,
    estimate_ringing_samples,
    filter_data,
    notch_filter,
    resample,
)

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

HERE = Path(__file__).resolve().parent
SAMPLE = HERE.parents[3] / "resources" / "data" / "MNE-sample-data"
RAW = SAMPLE / "MEG" / "sample" / "sample_audvis_raw.fif"
OUT = HERE / "filter_oracle.json"
PICKS = ["MEG 0113", "MEG 0112", "MEG 0111", "EEG 001", "EOG 061"]
STRIDE = 97
FREQS = [0.5, 1.0, 2.0, 5.0, 10.0, 20.0, 35.0, 40.0, 45.0, 60.0, 100.0, 200.0, 290.0]
IIR = dict(order=4, ftype="butter", output="sos")
BANDS = {"lowpass": (None, 40.0), "highpass": (1.0, None), "bandpass": (1.0, 40.0), "bandstop": (80.0, 20.0)}


def num(value) -> float:
    return float(f"{float(value):.15g}")


def values(vector) -> list:
    return [num(v) for v in np.ravel(vector)]


def stats(data) -> dict:
    data = np.atleast_2d(data)
    return {
        "shape": list(data.shape),
        "sum": values(data.sum(axis=1)),
        "sum_squares": values((data ** 2).sum(axis=1)),
        "traces": [values(row[::STRIDE]) for row in data],
    }


def stim_steps(stim) -> list:
    """The samples where a stimulus channel changes, with the value it changes to."""
    steps = np.flatnonzero(np.diff(stim)) + 1
    return [[int(k), int(stim[k])] for k in steps]


def response(sos, sfreq) -> dict:
    _, h = signal.sosfreqz(sos, worN=FREQS, fs=sfreq)
    return {"magnitude": values(np.abs(h)), "phase": values(np.angle(h))}


def main() -> None:
    raw = mne.io.read_raw_fif(RAW, verbose="error")
    raw.crop(tmax=20).load_data()
    sfreq = raw.info["sfreq"]
    x = raw.get_data(picks=PICKS)
    oracle = {
        "mne": mne.__version__,
        "raw": {"first_samp": int(raw.first_samp), "n_times": int(raw.n_times), "sfreq": sfreq},
        "picks": PICKS,
        "stride": STRIDE,
        "freqs": FREQS,
        "create_filter": {
            name: values(create_filter(None, sfreq, l_freq, h_freq, verbose="error"))
            for name, (l_freq, h_freq) in BANDS.items()
        },
        "notch_filter": stats(notch_filter(x, sfreq, np.arange(60, 241, 60), verbose="error")),
    }

    iir = {}
    for name, (l_freq, h_freq) in BANDS.items():
        if name == "bandstop":
            continue
        params = create_filter(None, sfreq, l_freq, h_freq, method="iir", iir_params=dict(IIR), verbose="error")
        f_pass = {"lowpass": h_freq, "highpass": l_freq, "bandpass": [l_freq, h_freq]}[name]
        constructed = construct_iir_filter(dict(IIR), f_pass, None, sfreq, name, return_copy=True, verbose="error")
        iir[name] = {
            "l_freq": l_freq,
            "h_freq": h_freq,
            "sos": [values(section) for section in params["sos"]],
            "padlen": int(params["padlen"]),
            "construct_padlen": int(constructed["padlen"]),
            "ringing": int(estimate_ringing_samples(params["sos"])),
            "response": response(params["sos"], sfreq),
            "filtered": stats(filter_data(x, sfreq, l_freq, h_freq, method="iir", iir_params=dict(IIR),
                                          verbose="error")),
        }
    oracle["iir"] = iir

    events = mne.find_events(raw, stim_channel="STI 014", verbose="error")
    resampled, resampled_events = raw.copy().resample(100.0, events=events, verbose="error")
    oracle["resample"] = {
        "fft_1_3": stats(resample(x, up=1.0, down=3.0, verbose="error")),
        "fft_2_3": stats(resample(x, up=2.0, down=3.0, verbose="error")),
        "polyphase_2_3": stats(resample(x, up=2.0, down=3.0, method="polyphase", verbose="error")),
        "raw_100": stats(resampled.get_data(picks=PICKS)),
        "raw_100_sfreq": resampled.info["sfreq"],
        "raw_100_first_samp": int(resampled.first_samp),
        "raw_100_lowpass": resampled.info["lowpass"],
        "events": events.tolist(),
        "raw_100_events": resampled_events.tolist(),
        "raw_100_stim": stim_steps(resampled.get_data(picks="STI 014")[0]),
    }
    oracle["detrend"] = {"order_0": stats(detrend(x, 0)), "order_1": stats(detrend(x, 1))}
    oracle["savgol"] = stats(raw.copy().pick(PICKS).savgol_filter(20.0, verbose="error").get_data())
    analytic = raw.copy().pick(PICKS).apply_hilbert(verbose="error").get_data()
    oracle["hilbert"] = {
        "real": stats(analytic.real),
        "imag": stats(analytic.imag),
        "envelope": stats(raw.copy().pick(PICKS).apply_hilbert(envelope=True, verbose="error").get_data()),
        "n_fft": int(mne.filter.next_fast_len(raw.n_times)),
    }
    OUT.write_text(json.dumps(oracle, separators=(",", ":")) + "\n")
    print({name: len(h) for name, h in oracle["create_filter"].items()},
          {name: (v["padlen"], v["ringing"]) for name, v in iir.items()})
    print(f"wrote {OUT.name}: {OUT.stat().st_size} bytes")


if __name__ == "__main__":
    main()
