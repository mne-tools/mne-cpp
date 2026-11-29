#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracles of test_tool_inverse_operator (mne_inverse_operator, mne_compute_mne).

The inputs are the sample files of mne-cpp-test-data: sample_audvis-ave.fif (set 1, "Left Auditory"),
sample_audvis-cov.fif and Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif. That forward solution names its channels
without the space ("MEG0113"); MNE-CPP matches channel names ignoring spaces, MNE-Python does not, so the forward
channels are renamed to the names of the evoked file here. Every inverse operator is made as mne_inverse_operator
makes it: the noise covariance regularised with mne.cov.regularize (mag = grad = eeg = 0.1 unless --reg is given,
proj=True, rank="full": in the complement of the SSP projectors), the bad channels of the forward solution, the
covariance and the --bad files, the projectors of the covariance (or of the --proj files) plus an average EEG
reference, loose = 0.2 and depth = 0.8 with limit_depth_chs=True.

inverse_oracle.json holds
  - for each operator the test makes: the number of channels and sources, the singular values and the dSPM noise
    normalisation of mne.minimum_norm.prepare_inverse_operator (nave of set 1, lambda2 = 1/9) of the selected sources;
  - for each mne_compute_mne run: mne.minimum_norm.apply_inverse of the selected sources at every 4th time point of
    the --tmin 80 --tmax 120 ms window, with the positions and normals of the sources for --dip;
  - the data predicted by the regularised minimum-norm model (--pred), as MNE-C's compute_mne_at computes it, from the
    prepared operator of MNE-Python.
The selected sources are every 100th source, the 20 strongest dSPM sources at 100 ms and the sources in lh.V1 and in
the right transverse temporal gyrus of rh.aparc.annot. pca-proj.fif (the PCA projectors of the evoked file),
diag-noproj-cov.fif (the diagonal of the noise covariance without projectors) and baselines.txt (the mean of
-200..0 ms per channel) are inputs of the test.

make_estimates_oracle.py of test_tool_inverse_estimates imports this module for the same operator and sources.

Run from this directory with the pinned reference environment: python make_inverse_oracle.py
"""

import json
import sys
from pathlib import Path

import numpy as np

import mne
from mne._fiff.proj import make_eeg_average_ref_proj
from mne.label import _read_annot
from mne.minimum_norm import apply_inverse, make_inverse_operator, prepare_inverse_operator

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
DATA = Path(__file__).resolve().parents[4] / "resources" / "data" / "mne-cpp-test-data"
SNR = 3.0
LAMBDA2 = 1.0 / SNR**2
TMIN_MS, TMAX_MS = 80.0, 120.0  # the --tmin/--tmax window of mne_compute_mne


def number(v):
    return float(f"{float(v):.9g}")


def numbers(a):
    return [number(v) for v in np.ravel(a)]


evoked = mne.read_evokeds(DATA / "MEG/sample/sample_audvis-ave.fif", condition=0)
names = {n.replace(" ", ""): n for n in evoked.ch_names}
fwd = mne.read_forward_solution(DATA / "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif")
mne.rename_channels(fwd["info"], {n: names[n] for n in fwd["info"]["ch_names"]})
fwd["sol"]["row_names"] = [names[n] for n in fwd["sol"]["row_names"]]
fwd_surf = mne.convert_forward_solution(fwd, surf_ori=True)
cov = mne.read_cov(DATA / "MEG/sample/sample_audvis-cov.fif")


def make_inverse(info, cov_raw, fixed=False, depth=0.8, meg=True, eeg=True, diag=False, reg=0.1, bads=(),
                 noise_cov=None):
    """The inverse operator mne_inverse_operator makes, see the module documentation."""
    info = info.copy()
    info["bads"] = sorted(set(info["bads"]) | set(cov_raw["bads"]) | set(bads))
    fwd_pick = mne.pick_types_forward(fwd_surf, meg=meg, eeg=eeg, exclude=[])
    if noise_cov is None:
        if cov_raw["diag"]:
            cov_raw = mne.Covariance(np.diag(cov_raw.data.astype(np.float64)), cov_raw.ch_names, cov_raw["bads"],
                                     cov_raw["projs"], cov_raw["nfree"])
        noise_cov = mne.cov.regularize(cov_raw, info, mag=reg, grad=reg, eeg=reg, proj=True, rank="full")
        if diag:
            noise_cov = noise_cov.as_diag()
    depth = None if depth is None else dict(exp=depth, limit_depth_chs=True)
    return make_inverse_operator(info, fwd_pick, noise_cov, loose=0.0 if fixed else 0.2, depth=depth, fixed=fixed)


inv = make_inverse(evoked.info, cov)
vertno = [s["vertno"] for s in inv["src"]]
src_list = [(h, int(v)) for h, verts in enumerate(vertno) for v in verts]
nsrc = len(src_list)

label_v1 = mne.read_label(DATA / "subjects/sample/label/lh.V1.label")
annot, ctab, annot_names = _read_annot(DATA / "subjects/sample/label/rh.aparc.annot")
tt_vertices = np.nonzero(annot == ctab[annot_names.index(b"transversetemporal"), 4])[0]
label_rh = mne.Label(tt_vertices, pos=inv["src"][1]["rr"][tt_vertices], hemi="rh", name="transversetemporal-rh",
                     subject="sample")

stc_dspm = apply_inverse(evoked, inv, LAMBDA2, "dSPM")
t100 = int(np.argmin(np.abs(stc_dspm.times - 0.1)))
peak = np.argsort(stc_dspm.data[:, t100])[::-1][:20]
v1_rows = np.nonzero(np.isin(vertno[0], label_v1.vertices))[0]
rh_rows = len(vertno[0]) + np.nonzero(np.isin(vertno[1], label_rh.vertices))[0]
ROWS = np.unique(np.concatenate([np.arange(0, nsrc, 100), peak, v1_rows, rh_rows]))

# Time columns of the --tmin/--tmax window as mne_compute_mne picks them (first >= tmin, last <= tmax)
times32 = evoked.times.astype(np.float32)
window = np.nonzero((times32 >= np.float32(TMIN_MS / 1000.0)) & (times32 <= np.float32(TMAX_MS / 1000.0)))[0]
window = np.arange(window[0], window[-1] + 1)
WINDOW_COLS = window[::4]


def stc_case(stc, cols=WINDOW_COLS, first=window[0], rows=ROWS):
    """Values of the selected sources; cols index the tool's output, which starts at column first of the data."""
    return {
        "times": numbers(stc.times[cols]),
        "cols": [int(c - first) for c in cols],
        "vertices": [src_list[r][1] for r in rows],
        "hemis": [src_list[r][0] for r in rows],
        "values": [numbers(stc.data[r, cols]) for r in rows],
    }


def operator_oracle(inv_op):
    """Channels, sources, singular values and dSPM noise normalisation of the selected sources of an operator."""
    prepared = prepare_inverse_operator(inv_op, evoked.nave, LAMBDA2, "dSPM")
    sing = np.sort(inv_op["sing"])[::-1]
    return {
        "nchan": int(inv_op["eigen_fields"]["ncol"]),
        "nsource": int(inv_op["nsource"]),
        "sing": numbers(sing[sing > 1e-6 * sing[0]]),
        "noise_norm": numbers(np.asarray(prepared["noisenorm"]).ravel()[ROWS]),
    }


def main():
    mne.write_proj(HERE / "pca-proj.fif", evoked.info["projs"][:3], overwrite=True)
    cov_diag = cov.copy().as_diag()
    cov_diag["projs"] = []
    cov_diag.save(HERE / "diag-noproj-cov.fif", overwrite=True)
    bl_mask = (evoked.times >= -0.2) & (evoked.times <= 0.0)
    with open(HERE / "baselines.txt", "w", encoding="utf-8") as f:
        f.write("# channel baseline (mean of -200..0 ms)\n")
        for name, value in zip(evoked.ch_names, evoked.data[:, bl_mask].mean(axis=1)):
            f.write(f"{name} {value:.9e}\n")

    # --noisecov diag-noproj-cov.fif --proj pca-proj.fif --diagnoise: the projectors come from the file
    info_proj = evoked.info.copy()
    with info_proj._unlock():
        info_proj["projs"] = mne.read_proj(HERE / "pca-proj.fif") + [make_eeg_average_ref_proj(evoked.info)]
    operators = {
        "meg_eeg": operator_oracle(inv),
        "meg_fixed_nodepth": operator_oracle(make_inverse(evoked.info, cov, fixed=True, depth=None, eeg=False)),
        "eeg_diag_reg": operator_oracle(make_inverse(evoked.info, cov, meg=False, diag=True, reg=0.05,
                                                     bads=["EEG 001"])),
        "proj_file_diag": operator_oracle(make_inverse(info_proj, mne.read_cov(HERE / "diag-noproj-cov.fif"),
                                                       diag=True)),
    }

    evoked_bl = evoked.copy().apply_baseline((-0.2, 0.0))
    evoked_nave = evoked.copy()
    evoked_nave.nave = 10
    cases = {
        "mne": stc_case(apply_inverse(evoked, inv, LAMBDA2, "MNE")),
        "dspm": stc_case(stc_dspm),
        "sloreta": stc_case(apply_inverse(evoked, inv, LAMBDA2, "sLORETA")),
        "dspm_normal": stc_case(apply_inverse(evoked, inv, LAMBDA2, "dSPM", pick_ori="normal")),
        "dspm_baseline": stc_case(apply_inverse(evoked_bl, inv, LAMBDA2, "dSPM")),
        "dspm_nave10": stc_case(apply_inverse(evoked_nave, inv, LAMBDA2, "dSPM")),
    }

    # Forward solution as data (--fwd, source columns 100..102 at 50 nAm, nave 1)
    inv_names = list(inv["noise_cov"].ch_names)
    gain = fwd["sol"]["data"][[fwd["sol"]["row_names"].index(n) for n in inv_names]][:, 100:103] * 50e-9
    info_fwd = mne.pick_info(evoked.info, mne.pick_channels(evoked.ch_names, inv_names, ordered=True))
    ev_fwd = mne.EvokedArray(gain, info_fwd, tmin=0.1, nave=1)
    cases["fwd_mne"] = stc_case(apply_inverse(ev_fwd, inv, LAMBDA2, "MNE"), cols=np.arange(3), first=0)

    # Positions and normals of the selected sources in the operator's coordinate frame (--dip)
    mne.minimum_norm.write_inverse_operator(HERE / "roundtrip-inv.fif", inv, overwrite=True)
    src_read = mne.minimum_norm.read_inverse_operator(HERE / "roundtrip-inv.fif")["src"]
    (HERE / "roundtrip-inv.fif").unlink()
    sources = {
        "rr": [numbers(src_read[h]["rr"][v]) for h, v in (src_list[r] for r in ROWS)],
        "nn": [numbers(src_read[h]["nn"][v]) for h, v in (src_list[r] for r in ROWS)],
    }

    # Data predicted by the regularised minimum-norm model (--pred), as MNE-C's compute_mne_at computes it
    prepared = prepare_inverse_operator(inv, evoked.nave, LAMBDA2, "MNE")
    data = evoked.copy().pick(inv_names).data[:, WINDOW_COLS]
    fields = prepared["eigen_fields"]["data"]
    weights = (prepared["sing"] * prepared["reginv"])[:, None]
    whitened = fields.T @ (weights * (fields @ (prepared["whitener"] @ (prepared["proj"] @ data))))
    eig, eigvec = prepared["noise_cov"]["eig"], prepared["noise_cov"]["eigvec"]
    predicted = eigvec.T @ (np.sqrt(np.maximum(eig, 0.0))[:, None] * whitened)
    pred_rows = np.arange(0, len(inv_names), 7)
    pred = {
        "channels": [inv_names[r] for r in pred_rows],
        "cols": [int(c - window[0]) for c in WINDOW_COLS],
        "values": [numbers(predicted[r]) for r in pred_rows],
    }

    oracle = {
        "generated_with": f"mne {mne.__version__}, numpy {np.__version__}",
        "snr": SNR,
        "nave": int(evoked.nave),
        "nsource": nsrc,
        "nsource_lh": int(len(vertno[0])),
        "operators": operators,
        "stc": cases,
        "sources": sources,
        "predicted": pred,
    }
    (HERE / "inverse_oracle.json").write_text(json.dumps(oracle, separators=(",", ":")) + "\n", encoding="utf-8")
    print("wrote", HERE / "inverse_oracle.json")


if __name__ == "__main__":
    main()
