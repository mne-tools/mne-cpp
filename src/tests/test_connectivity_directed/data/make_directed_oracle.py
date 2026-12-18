#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the mne-connectivity oracle of test_connectivity_directed.

Two VAR(1) processes x(t) = A x(t-1) + L z(t), z standard normal, 100 trials of 1000 samples each after 100 samples
of burn-in, with the noise drawn per trial as numpy.random.RandomState(seed).standard_normal((n_channels, 1100)),
which MNE-CPP draws the same with mne::RandomState:

- bivariate (seed 42): A = [[0.5, 0], [0.4, 0.5]], L = [[1, 0], [0.3, sqrt(0.91)]]: channel 0 drives channel 1,
  correlated innovations;
- trivariate (seed 7): A = [[0.5, 0, 0], [0.4, 0.5, 0], [0, 0.4, 0.5]], L = I: the chain 0 -> 1 -> 2.

directed_oracle.json holds a few samples and the sum of squares of each simulation (so that the test knows it
simulated the same data) and, for every ordered channel pair, Granger causality at the 501 frequencies of the FFT
of a trial from mne-connectivity 0.9.0:

    spectral_connectivity_epochs(data, method="gc", indices=([[seed]], [[target]]), mode="multitaper",
                                 sfreq=1000.0, fmin=0.0, fmax=np.inf, gc_n_lags=10)

mne-connectivity computes GC by the state-space method of Barnett and Seth from the multitaper cross-spectral
density; MNE-CPP fits the VAR by least squares. Both estimate the same closed form, which the test computes from A
and L. Run from this directory with the pinned reference environment and mne-connectivity 0.9.0 (the version
doc/parity/mne_python_parity.json pins; e.g. ``pip install --no-deps mne-connectivity==0.9.0 xarray``):
python make_directed_oracle.py
"""

import json
import sys
import warnings
from pathlib import Path

import numpy as np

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
N_TRIALS, N_TIMES, BURN = 100, 1000, 100
PROCESSES = {
    "bivariate": (42, np.array([[0.5, 0.0], [0.4, 0.5]]), np.array([[1.0, 0.0], [0.3, np.sqrt(0.91)]])),
    "trivariate": (7, np.array([[0.5, 0.0, 0.0], [0.4, 0.5, 0.0], [0.0, 0.4, 0.5]]), np.eye(3)),
}


def simulate(seed, a, lower):
    rs = np.random.RandomState(seed)
    n_ch = a.shape[0]
    data = np.empty((N_TRIALS, n_ch, N_TIMES))
    for trial in range(N_TRIALS):
        e = lower @ rs.standard_normal((n_ch, N_TIMES + BURN))
        x = np.zeros((n_ch, N_TIMES + BURN))
        for s in range(1, N_TIMES + BURN):
            x[:, s] = a @ x[:, s - 1] + e[:, s]
        data[trial] = x[:, BURN:]
    return data


def main():
    oracle = {"generator": "make_directed_oracle.py", "mne": mne.__version__,
              "mne_connectivity": mne_connectivity.__version__, "n_trials": N_TRIALS, "n_times": N_TIMES,
              "burn_in": BURN, "gc_n_lags": 10, "processes": {}}
    for name, (seed, a, lower) in PROCESSES.items():
        data = simulate(seed, a, lower)
        n_ch = a.shape[0]
        gc = {}
        for source in range(n_ch):
            for target in range(n_ch):
                if source == target:
                    continue
                with warnings.catch_warnings():
                    warnings.simplefilter("ignore")  # fmin=0 is below five cycles; every frequency is wanted
                    con = spectral_connectivity_epochs(
                        data, method="gc", indices=(np.array([[source]]), np.array([[target]])), mode="multitaper",
                        sfreq=float(N_TIMES), fmin=0.0, fmax=np.inf, gc_n_lags=10, verbose=False)
                gc[f"{source}->{target}"] = [float(f"{v:.12g}") for v in con.get_data()[0]]
        oracle["processes"][name] = {
            "seed": seed, "A": a.tolist(), "L": lower.tolist(),
            "first_samples": data[0][:, :4].tolist(), "sum_of_squares": float(np.sum(data ** 2)),
            "freqs": [float(f) for f in con.freqs], "gc": gc,
        }
    (HERE / "directed_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
