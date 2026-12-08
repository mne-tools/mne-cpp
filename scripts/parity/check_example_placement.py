#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Compare where the source-estimate examples place their activity with MNE-Python.
"""Compare where the source-estimate examples place their activity with MNE-Python.

Runs the built examples on the MNE sample data set with ``MNE_CPP_FIGURE_DIR`` set (so they write their figures
and exit) and repeats their computation in MNE-Python with the same files, method, SNR, regularisation, loose,
depth, condition, baseline and epochs:

``ex_inverse_mne``, ``ex_inverse_mne_raw``
    The estimate the example writes with ``--stcOut`` is compared value by value with
    ``mne.minimum_norm.apply_inverse``; the largest source after the stimulus, its hemisphere, aparc label and MRI
    position must agree.
``ex_clustered_inverse_mne``, ``ex_plot_source_estimate``, ``ex_clustered_inverse_mne_raw``
    A clustered estimate has no MNE-Python counterpart. The aparc.a2009s label of the cluster with the largest value,
    which the figure caption names, must be the label of MNE-Python's largest unclustered source of that hemisphere at
    the same time or a label next to it on the white surface.

The library itself is covered by the CTest ``test_inv_source_placement``; this script checks the examples and
their figures. It needs MNE-Python (any 1.11 environment) and the MNE sample data in
``resources/data/MNE-sample-data``.

Usage
-----
    python3 scripts/parity/check_example_placement.py --bin out/Release/examples
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
import zlib
from pathlib import Path

import numpy as np

import mne
from mne.label import _read_annot

REPO = Path(__file__).resolve().parents[2]
SAMPLE = REPO / "resources" / "data" / "MNE-sample-data"
MEG = SAMPLE / "MEG" / "sample"
SUBJECTS = SAMPLE / "subjects"


def caption(png: Path) -> str:
    """The Description text chunk of a PNG written by FigureWriter."""
    data = png.read_bytes()
    pos = 8
    while pos < len(data):
        length = int.from_bytes(data[pos:pos + 4], "big")
        kind = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + length]
        if kind == b"tEXt" and body.startswith(b"Description\0"):
            return body.split(b"\0", 1)[1].decode("latin-1")
        if kind == b"iTXt" and body.startswith(b"Description\0"):
            parts = body.split(b"\0", 5)
            text = parts[5]
            return (zlib.decompress(text) if parts[1][:1] == b"\1" else text).decode("utf-8")
        pos += 12 + length
    return ""


def run(bin_dir: Path, name: str, out: Path, *args: str) -> Path:
    """Runs an example with its figures written to out/name; returns that directory."""
    figures = out / name
    figures.mkdir(parents=True, exist_ok=True)
    for old in figures.glob("*.png"):
        old.unlink()
    env = dict(os.environ, MNE_CPP_FIGURE_DIR=str(figures), QT_QPA_PLATFORM="offscreen")
    exe = bin_dir / name
    done = subprocess.run([str(exe), *args], cwd=REPO, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=1200)
    if done.returncode != 0:
        raise RuntimeError(f"{name} failed:\n{done.stdout.decode(errors='replace')[-2000:]}")
    return figures


class Anatomy:
    """aparc and aparc.a2009s labels per vertex, the adjacency of the a2009s labels and the source positions."""

    def __init__(self, fwd):
        self.labels = {}
        self.adjacent = {}
        for atlas in ("aparc", "aparc.a2009s"):
            for h, hemi in enumerate(("lh", "rh")):
                annot, ctab, names = _read_annot(SUBJECTS / "sample" / "label" / f"{hemi}.{atlas}.annot")
                ids = {int(ctab[i, 4]): names[i].decode() for i in range(len(names))}
                per_vertex = np.array([ids.get(int(a), "unknown") for a in annot], dtype=object)
                self.labels[(atlas, h)] = per_vertex
                if atlas == "aparc.a2009s":
                    tris = fwd["src"][h]["tris"]
                    pairs = set()
                    for a, b in ((0, 1), (1, 2), (2, 0)):
                        for la, lb in zip(per_vertex[tris[:, a]], per_vertex[tris[:, b]]):
                            if la != lb:
                                pairs.add((la, lb))
                    adjacency = {}
                    for la, lb in pairs:
                        adjacency.setdefault(la, set()).add(lb)
                    self.adjacent[h] = adjacency
        # The source spaces of a forward solution are in head coordinates; the positions are reported in MRI coordinates
        head_to_mri = mne.transforms.invert_transform(fwd["mri_head_t"])
        self.rr = [mne.transforms.apply_trans(head_to_mri, s["rr"]) if s["coord_frame"] == mne.io.constants.FIFF.FIFFV_COORD_HEAD else s["rr"]
                   for s in fwd["src"]]

    def label(self, atlas, hemi, vertex):
        return self.labels[(atlas, hemi)][vertex]


def peak(stc, tmin=0.0):
    """The largest |value| from tmin on: row, column, and per hemisphere the largest row at that column."""
    first = int(np.searchsorted(stc.times, tmin))
    magnitude = np.abs(stc.data[:, first:])
    row, col = np.unravel_index(int(magnitude.argmax()), magnitude.shape)
    col += first
    n_lh = len(stc.vertices[0])
    per_hemi = [int(np.argmax(np.abs(stc.data[:n_lh, col]))), n_lh + int(np.argmax(np.abs(stc.data[n_lh:, col])))]
    return int(row), int(col), per_hemi


def describe(stc, anatomy, row):
    n_lh = len(stc.vertices[0])
    hemi = 0 if row < n_lh else 1
    vertex = int(stc.vertices[hemi][row - (0 if hemi == 0 else n_lh)])
    mm = 1000.0 * anatomy.rr[hemi][vertex]
    return hemi, vertex, f"{'lh' if hemi == 0 else 'rh'} vertex {vertex} {anatomy.label('aparc', hemi, vertex)}/" \
                         f"{anatomy.label('aparc.a2009s', hemi, vertex)} MRI ({mm[0]:.1f}, {mm[1]:.1f}, {mm[2]:.1f}) mm"


def inverse(info, fwd, cov, snr, reg=(0.05, 0.05, 0.1)):
    cov = mne.cov.regularize(cov, info, mag=reg[0], grad=reg[1], eeg=reg[2], proj=True)
    return mne.minimum_norm.make_inverse_operator(info, fwd, cov, loose=0.2, depth=0.8)


def compare_values(name, cpp_path, stc, anatomy, results):
    """Compares an STC an example wrote (lh rows, then rh rows) with an MNE-Python estimate."""
    cpp = mne.source_estimate._read_stc(str(cpp_path))
    a = cpp["data"]
    b = stc.data
    ok = a.shape == b.shape and np.array_equal(cpp["vertices"], np.concatenate(stc.vertices))
    error = float(np.abs(a - b).max() / np.abs(b).max()) if a.shape == b.shape else float("inf")
    row_cpp, col_cpp, _ = peak(mne.SourceEstimate(a, stc.vertices, stc.tmin, stc.tstep))
    row_py, col_py, hemis = peak(stc)
    same = ok and error < 1e-4 and row_cpp == row_py and col_cpp == col_py
    _, _, where = describe(stc, anatomy, row_py)
    hemi_text = "; ".join(describe(stc, anatomy, r)[2] + f" {abs(stc.data[r, col_py]):.1f}" for r in hemis)
    results.append((name, same, f"values max rel. error {error:.1e}; peak {abs(b[row_py, col_py]):.1f} at {1000 * stc.times[col_py]:.0f} ms, "
                                f"MNE-CPP {'same source and time' if same else f'row {row_cpp} col {col_cpp}'}: {where}; per hemisphere {hemi_text}"))


def compare_cluster(name, figures, stc, anatomy, results):
    """The cluster label of the figure caption against MNE-Python's unclustered estimate at the caption's time."""
    text = caption(sorted(figures.glob("*source_estimate.png"))[0])
    match = re.search(r"t = (-?\d+) ms.*the largest is at (lh|rh) (\S+?)\.$", text)
    if not match:
        results.append((name, False, f"caption not understood: {text}"))
        return
    t_ms, hemi_name, label = int(match.group(1)), match.group(2), match.group(3)
    hemi = 0 if hemi_name == "lh" else 1
    col = int(np.argmin(np.abs(stc.times * 1000.0 - t_ms)))
    n_lh = len(stc.vertices[0])
    rows = range(0, n_lh) if hemi == 0 else range(n_lh, stc.data.shape[0])
    best = max(rows, key=lambda r: abs(stc.data[r, col]))
    _, vertex, where = describe(stc, anatomy, best)
    expected = anatomy.label("aparc.a2009s", hemi, vertex)
    near = label == expected or label in anatomy.adjacent[hemi].get(expected, set())
    results.append((name, near, f"largest cluster at {t_ms} ms in {hemi_name} {label}; MNE-Python's largest unclustered source of {hemi_name} "
                                f"there: {where} ({'same label' if label == expected else 'adjacent label' if near else 'NOT adjacent'})"))


def epochs_average(event, tmin, tmax):
    raw = mne.io.read_raw_fif(MEG / "sample_audvis_raw.fif")
    # MNE-CPP's inverse operator adds the average EEG reference projector, as MNE-C does
    raw.set_eeg_reference(projection=True)
    events = mne.read_events(MEG / "sample_audvis_raw-eve.fif")
    epochs = mne.Epochs(raw, events, event, tmin, tmax, baseline=(None, 0), proj=True, reject=None, preload=True)
    return epochs.average(picks="all")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--bin", type=Path, default=REPO / "out" / "Release" / "examples", help="directory of the example binaries")
    parser.add_argument("--work", type=Path, default=REPO / "build" / "example_placement", help="directory for the figures and STC files")
    args = parser.parse_args()
    mne.set_log_level("ERROR")
    args.work.mkdir(parents=True, exist_ok=True)

    fwd = mne.read_forward_solution(MEG / "sample_audvis-meg-eeg-oct-6-fwd.fif")
    cov = mne.read_cov(MEG / "sample_audvis-cov.fif")
    anatomy = Anatomy(fwd)
    evokeds = mne.read_evokeds(MEG / "sample_audvis-ave.fif", baseline=(None, 0))
    results = []

    # ex_inverse_mne: the MEG+EEG inverse operator of the data set, 'Left Auditory', SNR 3
    stc_path = args.work / "ex_inverse_mne.stc"
    run(args.bin, "ex_inverse_mne", args.work, "--stcOut", str(stc_path))
    inv = mne.minimum_norm.read_inverse_operator(MEG / "sample_audvis-meg-eeg-oct-6-meg-eeg-inv.fif")
    compare_values("ex_inverse_mne", stc_path, mne.minimum_norm.apply_inverse(evokeds[0], inv, 1.0 / 9.0, "dSPM"), anatomy, results)

    # ex_inverse_mne_raw: the average of every epoch of event 1, -200 to 500 ms, all channels, SNR 1
    stc_path = args.work / "ex_inverse_mne_raw.stc"
    run(args.bin, "ex_inverse_mne_raw", args.work, "--stcOut", str(stc_path))
    average = epochs_average(1, -0.2, 0.5)
    compare_values("ex_inverse_mne_raw", stc_path, mne.minimum_norm.apply_inverse(average, inverse(average.info, fwd, cov, 1.0), 1.0, "dSPM"), anatomy, results)

    # The clustered examples against the unclustered estimate of the same data
    for name, evoked, snr in (("ex_clustered_inverse_mne", evokeds[0], 1.0), ("ex_plot_source_estimate", evokeds[1], 3.0)):
        figures = run(args.bin, name, args.work)
        compare_cluster(name, figures, mne.minimum_norm.apply_inverse(evoked, inverse(evoked.info, fwd, cov, snr), 1.0 / snr**2, "dSPM"), anatomy, results)
    figures = run(args.bin, "ex_clustered_inverse_mne_raw", args.work)
    average = epochs_average(1, -0.2, 0.4)
    compare_cluster("ex_clustered_inverse_mne_raw", figures, mne.minimum_norm.apply_inverse(average, inverse(average.info, fwd, cov, 1.0), 1.0, "dSPM"), anatomy, results)

    failures = 0
    for name, ok, text in results:
        print(f"{'OK  ' if ok else 'FAIL'} {name}: {text}")
        failures += 0 if ok else 1
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
