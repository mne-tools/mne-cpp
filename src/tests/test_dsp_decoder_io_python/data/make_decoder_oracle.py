#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of read_csp, read_spoc, read_ssd and read_xdawn_transformer (TASK 29, T29.2).

Fits the decoders as MNE-Python's tests of their save/read do (mne/decoding/tests: test_io_roundtrip of
test_csp.py, test_ssd_save_load, test_xdawn_save_load), saves them with MNE-Python (csp*.h5, spoc.h5, ssd.h5,
xdawn_transformer.h5) and writes decoder_oracle.json: the fitted attributes, test data and MNE-Python's
transform of it (and apply of the SSD).

``--verify`` loads the decoders MNE-CPP wrote (mnecpp_*.h5, written by test_dsp_decoder_io_python when
MNE_CPP_DECODER_FIXTURE_DIR names this directory) with MNE-Python's readers and writes what MNE-Python read and
its transform of the test data to mnecpp_written_oracle.json.

Run from this directory with the pinned reference environment:

    python make_decoder_oracle.py            # the MNE-Python decoders and decoder_oracle.json
    python make_decoder_oracle.py --verify   # mnecpp_written_oracle.json from the files MNE-CPP wrote
"""

import argparse
import json
import sys
from pathlib import Path

import mne
import numpy as np
from mne.decoding import CSP, SPoC, SSD, XdawnTransformer, read_csp, read_spoc, read_ssd, read_xdawn_transformer
from mne.filter import filter_data

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent


def simulate_ssd_data(n_trials=10, n_channels=20, n_samples=500, sfreq=250, n_components=5, snr=0.05, seed=42):
    """The instantaneous mixing model of simulate_data() in mne/decoding/tests/test_ssd.py, with fewer trials."""
    rng = np.random.default_rng(seed)
    mixing = np.linalg.svd(rng.standard_normal((n_channels, n_channels)))[0]
    sources = rng.standard_normal((n_trials * n_samples, n_components))
    sources = filter_data(sources.T, sfreq, l_freq=9, h_freq=12, l_trans_bandwidth=1, h_trans_bandwidth=1,
                          fir_design="firwin").T
    noise = rng.standard_normal((n_trials * n_samples, n_channels - n_components))
    x_s = (mixing[:, :n_components] @ sources.T).T
    x_n = (mixing[:, n_components:] @ noise.T).T
    x = snr * x_s / np.linalg.norm(x_s, "fro") + (1 - snr) * x_n / np.linalg.norm(x_n, "fro")
    # As epochs: MNE-Python's SSD fitted on continuous data transforms only data of the same length
    return x.T.reshape(n_channels, n_trials, n_samples).transpose(1, 0, 2)


def test_data():
    rng = np.random.default_rng(7)
    return rng.standard_normal((5, 10, 50)), rng.standard_normal((3, 20, 100))


def attributes(decoder):
    out = {}
    for name in ("filters_", "patterns_", "mean_", "std_", "evals_", "classes_", "picks_"):
        value = getattr(decoder, name, None)
        if value is not None:
            out[name] = {"shape": list(np.shape(value)), "data": np.asarray(value, dtype=float).ravel().tolist()}
    out["n_components"] = int(decoder.n_components)
    for name in ("transform_into", "log"):
        if hasattr(decoder, name):
            out[name] = getattr(decoder, name)
    return out


def transformed(decoder, x):
    y = np.asarray(decoder.transform(x), dtype=float)
    return {"shape": list(y.shape), "data": y.ravel().tolist()}


def describe(decoders, x_epochs, x_raw):
    out = {}
    for name, decoder in decoders.items():
        entry = attributes(decoder)
        x = x_raw if isinstance(decoder, SSD) else x_epochs
        entry["transform"] = transformed(decoder, x)
        if isinstance(decoder, SSD):
            applied = np.asarray(decoder.apply(x), dtype=float)
            entry["apply"] = {"shape": list(applied.shape), "data": applied.ravel().tolist()}
        out[name] = entry
    return out


def fit_decoders():
    rng = np.random.default_rng(42)
    x = rng.standard_normal((40, 10, 50))
    y = np.array([0] * 20 + [1] * 20)
    decoders = {
        "csp": CSP(n_components=4).fit(x, y),
        "csp_zscore": CSP(n_components=4, log=False).fit(x, y),
        "csp_space": CSP(n_components=3, transform_into="csp_space").fit(x, y),
    }
    rng = np.random.default_rng(42)
    x = rng.standard_normal((10, 10, 20))
    decoders["spoc"] = SPoC(n_components=4).fit(x, rng.standard_normal(10))
    x = simulate_ssd_data()
    info = mne.create_info(ch_names=x.shape[1], sfreq=250, ch_types="eeg")
    signal = dict(l_freq=9, h_freq=12, l_trans_bandwidth=1, h_trans_bandwidth=1)
    noise = dict(l_freq=8, h_freq=13, l_trans_bandwidth=1, h_trans_bandwidth=1)
    decoders["ssd"] = SSD(info, signal, noise, n_components=5).fit(x)
    rng = np.random.default_rng(42)
    x = rng.standard_normal((40, 10, 50))
    decoders["xdawn_transformer"] = XdawnTransformer(n_components=2).fit(x, rng.integers(0, 2, 40))
    return decoders


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--verify", action="store_true", help="read the decoders MNE-CPP wrote with MNE-Python")
    args = parser.parse_args()
    x_epochs, x_raw = test_data()
    if args.verify:
        readers = {"csp": read_csp, "spoc": read_spoc, "ssd": read_ssd, "xdawn_transformer": read_xdawn_transformer}
        decoders = {}
        for path in sorted(HERE.glob("mnecpp_*.h5")):
            kind = next(k for k in sorted(readers, key=len, reverse=True) if path.stem.startswith("mnecpp_" + k))
            decoders[path.name] = readers[kind](path)
        if not decoders:
            sys.exit("no mnecpp_*.h5 here: run test_dsp_decoder_io_python with MNE_CPP_DECODER_FIXTURE_DIR set first")
        oracle = {"generator": "make_decoder_oracle.py --verify", "mne": mne.__version__,
                  "decoders": describe(decoders, x_epochs, x_raw)}
        (HERE / "mnecpp_written_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")
        return
    decoders = fit_decoders()
    for name, decoder in decoders.items():
        decoder.save(HERE / f"{name}.h5", overwrite=True)
    # What MNE-Python reads back is what it fitted; the oracle is of the files
    reread = {"csp": read_csp, "csp_zscore": read_csp, "csp_space": read_csp, "spoc": read_spoc, "ssd": read_ssd,
              "xdawn_transformer": read_xdawn_transformer}
    loaded = {name: reread[name](HERE / f"{name}.h5") for name in decoders}
    oracle = {"generator": "make_decoder_oracle.py", "mne": mne.__version__,
              "x_epochs": {"shape": list(x_epochs.shape), "data": x_epochs.ravel().tolist()},
              "x_raw": {"shape": list(x_raw.shape), "data": x_raw.ravel().tolist()},
              "decoders": describe(loaded, x_epochs, x_raw)}
    (HERE / "decoder_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
