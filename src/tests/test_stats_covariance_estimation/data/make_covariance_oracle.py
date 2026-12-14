#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of test_stats_covariance_estimation: the noise covariance estimators of
mne.compute_covariance(method=...) and mne.compute_raw_covariance(method=...) on the MNE sample data.

The epochs are those of the tutorial "Source localization with MNE, dSPM, sLORETA, and eLORETA": the left-ear tones
(event 1) of sample_audvis_filt-0-40_raw.fif from -0.2 to 0.5 s, baseline (None, 0), rejected at grad 4000e-13,
mag 4e-12 and eog 150e-6, the covariance of tmax=0.0. The cases:

- tutorial: picks=("meg", "eog"), proj=True, method=["shrunk", "empirical"], rank=None - the tutorial verbatim;
- auto: the same epochs, method="auto", rank=None (shrunk, diagonal_fixed, empirical);
- meg_eeg: picks=("meg", "eeg", "eog"), proj=True, method=["shrunk", "empirical"], rank=None (MNE Analyze's
  default channels; the EEG cross-covariances of shrunk are zero);
- full: picks=("mag", "eeg", "eog") without projection (reject mag and eog), rank="full", every method:
  empirical, diagonal_fixed, shrinkage, shrunk, ledoit_wolf, oas, pca (svd_solver="full") and factor_analysis
  (svd_method="lapack"), the exact solvers MNE-CPP uses;
- evoked: the tutorial's epochs.average().pick("meg") of the same epochs (nave, channels, the RMS of each channel
  and the RMS over the channels at each time);
- raw: mne.compute_raw_covariance(raw, tmin=0, tmax=30, method=["shrunk", "empirical"], rank=None) of the MEG and
  EEG channels.

Per estimate, best first: the method, its log-likelihood, nfree, the shrinkage per channel type (shrunk,
ledoit_wolf, oas, shrinkage) or the number of components and their scores (pca, factor_analysis), the Frobenius
norm, the diagonal and C @ V for V[i, j] = cos(0.7 (i + 1) (j + 1)), j < 3, which checks the whole matrix. With
projectors (rank below the channels) MNE-Python's shrunk, ledoit_wolf, oas and diagonal_fixed depend on the arbitrary
basis its LAPACK gives the subspace; "basis_spread" holds how far the shrunk covariance moves when scipy's evr
driver gives that basis instead of evd (mne.utils.eigh), the size of that dependence.

Run from this directory with the pinned reference environment (scripts/parity/reference_lock.json) and the MNE
sample data in resources/data/MNE-sample-data: python make_covariance_oracle.py
"""

import inspect
import json
import sys
import warnings
from pathlib import Path

import numpy as np
from scipy import linalg

import mne
import mne.cov as mne_cov
import mne.fixes

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")
warnings.filterwarnings("ignore")


# MNE-Python 1.13 made the parameters of diagonal_fixed's estimator after grad, mag and eeg keyword-only (#13938), and
# its get_params() lists positional parameters only (inspect.getfullargspec(...).args), so the copies sklearn clones
# for the cross-validated log-likelihood fall back to assume_centered=False instead of the True the estimate itself
# uses: cov["loglik"] of diagonal_fixed moves by about 1e-6 relative (-738.4074 -> -738.4065) while the covariance
# does not. MNE-CPP scores the estimator it fits, as MNE-Python 1.11 did; the oracle records that value.
def _param_names(self):
    spec = inspect.getfullargspec(self.__init__)
    return spec.args[1:] + spec.kwonlyargs


mne.fixes._EstimatorMixin._param_names = _param_names

HERE = Path(__file__).resolve().parent
SAMPLE = Path(__file__).resolve().parents[4] / "resources" / "data" / "MNE-sample-data" / "MEG" / "sample"
RAW = SAMPLE / "sample_audvis_filt-0-40_raw.fif"
REJECT = dict(grad=4000e-13, mag=4e-12, eog=150e-6)


def number(v):
    return None if v is None else float(f"{float(v):.12g}")


def numbers(a):
    return [number(v) for v in np.ravel(a)]


def sketch(data):
    n = data.shape[0]
    v = np.cos(0.7 * np.outer(np.arange(1, n + 1), np.arange(1, 4)))
    return [numbers(row) for row in (data @ v).T]


def estimate(cov):
    out = {
        "method": cov["method"],
        "loglik": number(cov.get("loglik")),
        "nfree": int(cov["nfree"]),
        "channels": len(cov.ch_names),
        "norm": number(np.linalg.norm(cov.data)),
        "diagonal": numbers(np.diag(cov.data)),
        "sketch": sketch(cov.data),
    }
    est = cov.get("estimator")
    if isinstance(getattr(est, "shrinkage", None), list):
        out["shrinkage"] = [[t, number(c)] for t, c, _ in est.shrinkage]
    elif cov["method"] == "shrinkage":
        out["shrinkage"] = [["all", number(est.shrinkage)]]
    if "best" in cov:
        out["n_components"] = int(cov["best"])
        out["candidates"] = [int(r) for r in cov["ranks"]]
        out["scores"] = [None if np.isnan(s) else number(s) for s in cov["scores"]]
    return out


def as_list(covs):
    return covs if isinstance(covs, list) else [covs]


def epochs_of(raw, events, picks, proj, reject):
    return mne.Epochs(raw, events, dict(aud_l=1), -0.2, 0.5, proj=proj, picks=picks, baseline=(None, 0), reject=reject, preload=True)


def case(epochs, method, rank, method_params=None):
    covs = mne.compute_covariance(epochs, tmax=0.0, method=method, rank=rank, method_params=method_params, return_estimators=True)
    return {"epochs": len(epochs), "channels": len(covs[0].ch_names) if isinstance(covs, list) else len(covs.ch_names),
            "estimates": [estimate(c) for c in as_list(covs)]}


def main():
    raw = mne.io.read_raw_fif(RAW, preload=True)
    events = mne.find_events(raw, stim_channel="STI 014")
    raw.info["bads"] = ["MEG 2443", "EEG 053"]
    oracle = {"mne_version": mne.__version__, "raw": RAW.name, "event_id": 1, "tmin": -0.2, "tmax": 0.5, "cov_tmax": 0.0, "cases": {}}

    meg = epochs_of(raw, events, ("meg", "eog"), True, REJECT)
    oracle["cases"]["tutorial"] = case(meg, ["shrunk", "empirical"], None)
    # The evoked response of the tutorial, epochs.average().pick("meg")
    evoked = meg.average().pick("meg")
    oracle["evoked"] = {
        "comment": evoked.comment,
        "nave": int(evoked.nave),
        "channels": len(evoked.ch_names),
        "bads": evoked.info["bads"],
        "projs": [p["desc"] for p in evoked.info["projs"]],
        "tmin": number(evoked.times[0]),
        "tmax": number(evoked.times[-1]),
        "samples": len(evoked.times),
        "norm": number(np.linalg.norm(evoked.data)),
        "rms": numbers(np.sqrt(np.mean(evoked.data**2, axis=1))),
        "gfp": numbers(np.sqrt(np.mean(evoked.data**2, axis=0))),
    }
    oracle["cases"]["auto"] = case(meg, "auto", None)
    oracle["cases"]["meg_eeg"] = case(epochs_of(raw, events, ("meg", "eeg", "eog"), True, REJECT), ["shrunk", "empirical"], None)
    full = epochs_of(raw, events, ("mag", "eeg", "eog"), False, dict(mag=4e-12, eog=150e-6))
    every = ["empirical", "diagonal_fixed", "shrinkage", "shrunk", "ledoit_wolf", "oas", "pca", "factor_analysis"]
    params = {"pca": {"svd_solver": "full"}, "factor_analysis": {"svd_method": "lapack"}}
    oracle["cases"]["full"] = case(full, every, "full", params)
    raw_covs = mne.compute_raw_covariance(raw, tmin=0, tmax=30, method=["shrunk", "empirical"], rank=None, return_estimators=True)
    oracle["cases"]["raw"] = {"channels": len(raw_covs[0].ch_names), "estimates": [estimate(c) for c in raw_covs]}

    # How much the shrunk covariance of the tutorial depends on the LAPACK driver of the subspace basis
    tutorial = oracle["cases"]["tutorial"]["estimates"]
    shrunk = mne.compute_covariance(meg, tmax=0.0, method="shrunk", rank=None)
    orig = mne_cov._eigvec_subspace

    def evr(eig, eigvec, mask):
        p = np.eye(len(eigvec)) - eigvec[~mask].T @ eigvec[~mask]
        e, v = linalg.eigh(p, driver="evr")
        return e, v.T

    mne_cov._eigvec_subspace = evr
    shrunk_evr, empirical_evr = mne.compute_covariance(meg, tmax=0.0, method=["shrunk", "empirical"], rank=None, return_estimators=True)
    mne_cov._eigvec_subspace = orig
    oracle["basis_spread"] = {
        "shrunk_relative": number(np.linalg.norm(shrunk_evr.data - shrunk.data) / np.linalg.norm(shrunk.data)),
        "loglik_shrunk": [number(tutorial[0]["loglik"]), number(shrunk_evr["loglik"])],
        "loglik_empirical": [number(tutorial[1]["loglik"]), number(empirical_evr["loglik"])],
    }
    for name, c in oracle["cases"].items():
        print(name, [(e["method"], e["loglik"], e.get("shrinkage"), e.get("n_components")) for e in c["estimates"]])
    print("basis spread", oracle["basis_spread"])
    (HERE / "covariance_oracle.json").write_text(json.dumps(oracle) + "\n", encoding="utf-8")
    print("wrote", HERE / "covariance_oracle.json")


if __name__ == "__main__":
    main()
