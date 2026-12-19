#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the mne_connectivity oracle of test_spectral_connectivity.

The input is data_spectral_connectivity.txt of the MNE-CPP test data: 72 trials of two channels and 1803 samples,
two rows per trial. mne_connectivity.spectral_connectivity_epochs computes the connectivity of channel 0 (seed) to
channel 1 (target) at every frequency of the FFT of the whole trial, as ConnectivityData with its FFT size set to
the trial length and the "hanning" window gives MNE-CPP's metrics:

    spectral_connectivity_epochs(data, method=method, indices=([0], [1]), mode="fourier", sfreq=1803.0,
                                 fmin=0.0, fmax=np.inf)

(mode="fourier" tapers each trial with np.hanning; the sampling frequency only labels the frequencies).
connectivity_oracle.json holds, per method, the mean over the 902 frequencies, which is what MNE-CPP's
ConnectivityNetwork of the pair holds, and the largest difference per frequency from the reference files of
mne-cpp-test-data/Result/Connectivity, which an earlier MNE-Python computed.

MNE-CPP's XCOR, the peak over the lags of the absolute normalised cross-correlation averaged over the trials, has no
counterpart in mne-connectivity; its closed form is scipy's:

    np.mean([np.max(np.abs(scipy.signal.correlate(x - x.mean(), y - y.mean(), "full")))
             / (np.linalg.norm(x - x.mean()) * np.linalg.norm(y - y.mean())) for x, y in data])

(the reference file ref_spectral_connectivity_xcor.txt of mne-cpp-test-data is of MNE-CPP's earlier XCOR, the
convolution of the tapered spectra without normalisation, and is not used).

Run from this directory with the pinned reference environment, mne-connectivity 0.9.0 (the version
doc/parity/mne_python_parity.json pins; e.g. ``pip install --no-deps mne-connectivity==0.9.0 xarray``) and the
MNE-CPP test data in resources/data/mne-cpp-test-data: python make_connectivity_oracle.py
"""

import json
import sys
import warnings
from pathlib import Path

import numpy as np
from scipy.signal import correlate

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
import mne_connectivity  # noqa: E402
from mne_connectivity import spectral_connectivity_epochs  # noqa: E402

if mne_connectivity.__version__ != "0.9.0":
    sys.exit(f"mne-connectivity 0.9.0 is the reference, not {mne_connectivity.__version__}")
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
DATA = Path(__file__).resolve().parents[4] / "resources" / "data" / "mne-cpp-test-data"
# mne_connectivity's method, the suffix of the reference file of mne-cpp-test-data
METHODS = {"coh": "coh", "imcoh": "imagcoh", "plv": "plv", "pli": "pli", "pli2_unbiased": "pli2", "wpli": "wpli",
           "wpli2_debiased": "wpli2"}


def main():
    trials = np.loadtxt(DATA / "MEG" / "sample" / "data_spectral_connectivity.txt")
    data = trials.reshape(-1, 2, trials.shape[1])
    oracle = {"generator": "make_connectivity_oracle.py", "mne": mne.__version__,
              "mne_connectivity": mne_connectivity.__version__, "n_epochs": int(data.shape[0]),
              "n_times": int(data.shape[2]), "methods": {}}
    for method, suffix in METHODS.items():
        with warnings.catch_warnings():
            warnings.simplefilter("ignore")  # fmin=0 is below five cycles; every frequency is wanted here
            con = spectral_connectivity_epochs(data, method=method, indices=(np.array([0]), np.array([1])),
                                               mode="fourier", sfreq=float(data.shape[2]), fmin=0.0, fmax=np.inf,
                                               verbose=False)
        values = con.get_data()[0]
        reference = np.loadtxt(DATA / "Result" / "Connectivity" / f"ref_spectral_connectivity_{suffix}.txt")
        oracle["methods"][method] = {"mean": float(values.mean()), "n_freqs": int(values.size),
                                     "max_abs_diff_to_reference_file": float(np.max(np.abs(values - reference)))}
    peaks = []
    for x, y in data:
        x = x - x.mean()
        y = y - y.mean()
        peaks.append(np.max(np.abs(correlate(x, y, mode="full"))) / (np.linalg.norm(x) * np.linalg.norm(y)))
    oracle["xcorr_peak"] = {"mean": float(np.mean(peaks)), "first_trial": float(peaks[0])}
    (HERE / "connectivity_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
