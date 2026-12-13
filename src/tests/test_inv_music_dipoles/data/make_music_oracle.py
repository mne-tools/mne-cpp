#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of RAP-MUSIC and TRAP-MUSIC in the Dipoles step of MNE Analyze.

The scans are those of the MNE-Python examples "Compute Rap-Music on evoked data" and "Compute Trap-Music on evoked
data" (plot_rap_music.py, plot_trap_music.py) on the MNE sample data, for the left-ear tones:

    evoked = mne.read_evokeds("sample_audvis-ave.fif", "Left Auditory", baseline=(None, 0)).crop(0.05, 0.15)
    evoked.pick(picks="meg", exclude="bads")
    forward = mne.read_forward_solution("sample_audvis-meg-eeg-oct-6-fwd.fif")
    dipoles = mne.beamformer.rap_music(evoked, forward, "sample_audvis-cov.fif", n_dipoles=2)   # and trap_music

music_oracle.json holds, per scan (rap_music and trap_music with two dipoles, trap_music with three, rap_music with two
of the forward solution with fixed orientations normal to the cortex, convert_forward_solution(fwd, surf_ori=True,
force_fixed=True)), every dipole in
the order found: its source (index in the forward solution, hemisphere and vertex of the source space), position in
head and MRI surface RAS coordinates (mm), orientation, amplitude (nAm) and goodness of fit (%) at every time, the time
of the largest amplitude, the subspace correlation of the scan that found it, and the aparc label of its vertex; and
the variance of the whitened data the dipoles explain. The subspace correlations are not returned by MNE-Python: they
come from a replica of the scan in mne.beamformer._rap_music, made of its own functions, whose dipoles are checked to
be MNE-Python's.

Run from this directory with the pinned reference environment and the MNE sample data in
resources/data/MNE-sample-data: python make_music_oracle.py
"""

import json
import sys
from pathlib import Path

import numpy as np

import mne
from mne.beamformer._compute_beamformer import _prepare_beamformer_input
from mne.beamformer._rap_music import _compute_proj, _compute_subcorr
from mne.forward import convert_forward_solution, is_fixed_orient
from mne.transforms import apply_trans, invert_transform
from mne.utils import _check_info_inv

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
SAMPLE = Path(__file__).resolve().parents[4] / "resources" / "data" / "MNE-sample-data"
SUBJECTS = SAMPLE / "subjects"
MEG_DIR = SAMPLE / "MEG" / "sample"
AVE = MEG_DIR / "sample_audvis-ave.fif"
COV = MEG_DIR / "sample_audvis-cov.fif"
FWD = MEG_DIR / "sample_audvis-meg-eeg-oct-6-fwd.fif"
TRANS = MEG_DIR / "sample_audvis_raw-trans.fif"
CONDITION = "Left Auditory"
TMIN, TMAX = 0.05, 0.15
SCANS = {"rap_music": (False, 2, False), "trap_music": (True, 2, False), "trap_music_3": (True, 3, False), "rap_music_fixed": (False, 2, True)}


def number(v, digits=9):
    return float(f"{float(v):.{digits}g}")


def numbers(a, digits=9):
    return [number(v, digits) for v in np.ravel(a)]


def aparc_names(subject):
    names = []
    for hemi in ("lh", "rh"):
        labels = mne.read_labels_from_annot(subject, "aparc", hemi, subjects_dir=SUBJECTS)
        nvert = len(mne.read_surface(SUBJECTS / subject / "surf" / f"{hemi}.white")[0])
        per_vertex = ["unknown"] * nvert
        for label in labels:
            # Named as MNE Analyze names a vertex's label: without the hemisphere, which is given apart
            for v in label.vertices:
                per_vertex[v] = label.name.rsplit("-", 1)[0]
        names.append(per_vertex)
    return names


def correlations(evoked, forward, noise_cov, n_dipoles, use_trap):
    """The scan of mne.beamformer._rap_music._apply_rap_music, step by step: the source and subspace correlation of each dipole."""
    info = evoked.info
    picks = _check_info_inv(info, forward, data_cov=None, noise_cov=noise_cov)
    info = mne.pick_info(info, picks)
    if forward["surf_ori"] and not is_fixed_orient(forward):
        forward = convert_forward_solution(forward, surf_ori=False)
    is_free_ori, info, _, _, G, whitener, _, _ = _prepare_beamformer_input(info, forward, noise_cov=noise_cov, rank=None)
    M = whitener @ evoked.data[picks]
    _, eig_vectors = np.linalg.eigh(M @ M.T)
    phi_sig = eig_vectors[:, -n_dipoles:]
    n_orient = 3 if is_free_ori else 1
    G = G.reshape((G.shape[0], -1, n_orient))
    A = np.empty((G.shape[0], n_dipoles))
    G_proj, phi_sig_proj = G.copy(), phi_sig.copy()
    found = []
    for k in range(n_dipoles):
        best, best_idx, best_ori = -1.0, 0, None
        for i in range(G.shape[1]):
            c, ori = _compute_subcorr(G_proj[:, i], phi_sig_proj)
            if c > best:
                best, best_idx, best_ori = c, i, ori
        found.append((best_idx, float(best)))
        A[:, k] = G[:, best_idx] @ best_ori
        projection = _compute_proj(A[:, : k + 1])
        G_proj = np.einsum("ab,bso->aso", projection, G)
        phi_sig_proj = projection @ phi_sig
        if use_trap:
            phi_sig_proj = phi_sig_proj[:, -(n_dipoles - k) :]
    return found, len(picks)


def main():
    trans = mne.read_trans(TRANS)
    head_mri = trans if trans["from"] == mne.io.constants.FIFF.FIFFV_COORD_HEAD else invert_transform(trans)
    labels = aparc_names("sample")
    evoked = mne.read_evokeds(AVE, condition=CONDITION, baseline=(None, 0)).crop(TMIN, TMAX)
    evoked.pick(picks="meg", exclude="bads")
    free = mne.read_forward_solution(FWD)
    fixed = mne.convert_forward_solution(free, surf_ori=True, force_fixed=True)
    noise_cov = mne.read_cov(COV)
    nuse = [s["nuse"] for s in free["src"]]
    scans = {}
    for key, (use_trap, n_dipoles, use_fixed) in SCANS.items():
        forward = fixed if use_fixed else free
        method = mne.beamformer.trap_music if use_trap else mne.beamformer.rap_music
        dipoles, residual = method(evoked, forward, noise_cov, n_dipoles=n_dipoles, return_residual=True)
        found, channels = correlations(evoked, forward, noise_cov, n_dipoles, use_trap)
        # The variance of the whitened data the dipoles explain, as MNE-Python logs it
        whitener, _ = mne.cov.compute_whitener(noise_cov, evoked.info)
        data = whitener @ evoked.data
        rest = whitener @ residual.data
        explained = 100.0 * (1.0 - (rest * rest).sum() / (data * data).sum())
        entries = []
        for dipole, (source, correlation) in zip(dipoles, found):
            assert np.allclose(dipole.pos[0], forward["source_rr"][source]), "the replica of the scan found another source"
            hemi = 0 if source < nuse[0] else 1
            vertex = int(forward["src"][hemi]["vertno"][source - (0 if hemi == 0 else nuse[0])])
            mri = apply_trans(head_mri, dipole.pos[0])
            peak = int(np.argmax(np.abs(dipole.amplitude)))
            entries.append(
                {
                    "source": int(source),
                    "hemi": hemi,
                    "vertex": vertex,
                    "label": labels[hemi][vertex],
                    "correlation": number(correlation),
                    "pos_head_mm": numbers(dipole.pos[0] * 1000.0),
                    "pos_mri_mm": numbers(mri * 1000.0),
                    "ori": numbers(dipole.ori[peak]),
                    "amplitude_nam": numbers(dipole.amplitude * 1e9),
                    "gof": numbers(dipole.gof),
                    "peak": {"index": peak, "time_ms": number(dipole.times[peak] * 1000.0), "amplitude_nam": number(dipole.amplitude[peak] * 1e9), "gof": number(dipole.gof[peak])},
                }
            )
            print(key, "source", source, "hemi", hemi, "vertex", vertex, labels[hemi][vertex], "corr", correlation, "mri", mri * 1000.0, "peak", dipole.times[peak] * 1000.0, dipole.amplitude[peak] * 1e9)
        scans[key] = {"n_dipoles": n_dipoles, "channels": channels, "explained_percent": number(explained), "dipoles": entries}
        print(key, "explained", explained)

    oracle = {
        "mne_version": mne.__version__,
        "numpy_version": np.__version__,
        "condition": CONDITION,
        "tmin": TMIN,
        "tmax": TMAX,
        "times_ms": numbers(evoked.times * 1000.0),
        "scans": scans,
    }
    (HERE / "music_oracle.json").write_text(json.dumps(oracle) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
