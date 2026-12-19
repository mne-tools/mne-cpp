#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the mne-connectivity oracle of AmplitudeEnvelopeCorrelation::envelopeCorrelation()
(test_connectivity_amplitude_envelope_correlation).

The input is computed, not stored: 3 epochs of 4 amplitude-modulated oscillations with a weaker one of higher frequency
added, 151 samples each at 100 Hz (151 is no product of 2, 3 and 5: the Hilbert transform is zero padded to 160),

    x[e, k, n] = (1 + 0.5 sin(2 pi (0.7 + 0.3 k + 0.2 e) t)) sin(2 pi (10 + k) t + 0.4 k + e)
                 + 0.2 sin(2 pi 23.7 (k + 1) t + e k),   t = n / 100,

and mne-connectivity 0.9.0 computes

    envelope_correlation(x, orthogonalize, log, absolute).combine()        # the mean over the epochs
    envelope_correlation(x[:1], orthogonalize="pairwise").get_data("dense")   # the first epoch

for orthogonalize="pairwise" (absolute or not, log or not) and False. envelope_correlation_oracle.json holds the
4 x 4 matrices.

Run from this directory with the pinned reference environment and mne-connectivity 0.9.0 (the version
doc/parity/mne_python_parity.json pins; e.g. ``pip install --no-deps --target <dir> mne-connectivity==0.9.0 xarray``
and that directory on PYTHONPATH): python make_envelope_correlation_oracle.py
"""

import json
import sys
from pathlib import Path

import numpy as np

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
import mne_connectivity  # noqa: E402
from mne_connectivity import envelope_correlation  # noqa: E402

if mne_connectivity.__version__ != "0.9.0":
    sys.exit(f"mne-connectivity 0.9.0 is the reference, not {mne_connectivity.__version__}")

HERE = Path(__file__).resolve().parent
EPOCHS, SIGNALS, SAMPLES, SFREQ = 3, 4, 151, 100.0
OPTIONS = {"pairwise": dict(orthogonalize="pairwise"), "pairwise_log": dict(orthogonalize="pairwise", log=True),
           "pairwise_signed": dict(orthogonalize="pairwise", absolute=False), "none": dict(orthogonalize=False)}


def data():
    t = np.arange(SAMPLES) / SFREQ
    x = np.empty((EPOCHS, SIGNALS, SAMPLES))
    for e in range(EPOCHS):
        for k in range(SIGNALS):
            x[e, k] = ((1 + 0.5 * np.sin(2 * np.pi * (0.7 + 0.3 * k + 0.2 * e) * t))
                       * np.sin(2 * np.pi * (10 + k) * t + 0.4 * k + e)
                       + 0.2 * np.sin(2 * np.pi * 23.7 * (k + 1) * t + e * k))
    return x


def main():
    x = data()
    oracle = {"generator": "make_envelope_correlation_oracle.py", "mne": mne.__version__,
              "mne_connectivity": mne_connectivity.__version__, "epochs": EPOCHS, "signals": SIGNALS,
              "samples": SAMPLES, "sfreq": SFREQ, "combined": {}}
    for key, options in OPTIONS.items():
        combined = envelope_correlation(x, verbose=False, **options).combine()
        oracle["combined"][key] = {"orthogonalize": options["orthogonalize"] or "none",
                                   "log": options.get("log", False), "absolute": options.get("absolute", True),
                                   "matrix": combined.get_data(output="dense")[:, :, 0].tolist()}
    first = envelope_correlation(x[:1], orthogonalize="pairwise", verbose=False)
    oracle["first_epoch_pairwise"] = first.get_data(output="dense")[0, :, :, 0].tolist()
    (HERE / "envelope_correlation_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
