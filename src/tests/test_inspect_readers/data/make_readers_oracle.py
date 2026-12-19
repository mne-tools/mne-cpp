#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write readers_oracle.json for test_inspect_readers.

For every file of MNE-Python's testing data and sample data (~/mne_data or MNE_DATA) of a kind MNE Inspect lists,
what MNE-Python reads from it with the reader of that kind and its defaults: the kind (MNE-CPP's name), the numbers MNE
Inspect shows (channels, sampling frequency, samples, data sets and their nave, epochs, sources, surfaces, points, ...).
A file MNE-Python does not read (with its defaults: no raw data of Internal Active Shielding) and a recording without
data channels are left out; MNE-CPP must give an error for them, never crash. Run with the pinned MNE-Python
(scripts/parity/reference_lock.json); the test reads the files where they are and compares.
"""

import json
import os
import sys
import warnings
from pathlib import Path

import mne
import nibabel as nib
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")
warnings.simplefilter("ignore")

DATASETS = ("MNE-testing-data", "MNE-sample-data")

# The FreeSurfer surfaces of a subject's surf folder MNE-CPP names as lh.<name> and rh.<name>
SURFACES = ("pial", "white", "inflated", "orig", "smoothwm", "sphere", "sphere.reg", "inflated_pre", "pial-outer-smoothed", "seghead")


def data_root() -> Path:
    env = os.environ.get("MNE_DATA")
    return Path(env) if env else Path.home() / "mne_data"


def fiff_kind(name: str) -> str | None:
    """The kind of a FIFF file by MNE's names, as MNE-CPP finds it first."""
    for suffixes, kind in (
        (("-bem-sol.fif", "_bem-sol.fif", "-sol.fif"), "bem_solution"),
        (("-bem.fif", "_bem.fif", "-head.fif", "-head-dense.fif", "-head-sparse.fif"), "bem"),
        (("-trans.fif", "_trans.fif"), "transform"),
        (("-inv.fif", "_inv.fif"), "inverse"),
        (("-fwd.fif", "_fwd.fif"), "forward"),
        (("-cov.fif", "_cov.fif"), "covariance"),
        (("-src.fif", "_src.fif"), "source_space"),
        (("-ave.fif", "_ave.fif"), "evoked"),
        (("-epo.fif", "_epo.fif"), "epochs"),
        (("-eve.fif", "_eve.fif"), "events"),
        (("-proj.fif", "_proj.fif"), "projectors"),
        (("-dig.fif", "_dig.fif"), "digitizer"),
    ):
        if name.endswith(suffixes):
            return kind
    return None


def fiff_kind_by_content(path: Path) -> str | None:
    """The kind of a FIFF file by its blocks, in the order MNE-CPP checks them."""
    from mne._fiff.constants import FIFF
    from mne._fiff.open import fiff_open
    from mne._fiff.tree import dir_tree_find

    try:
        fid, tree, _ = fiff_open(path)
        fid.close()
    except Exception:
        return None
    for block, kind in (
        (FIFF.FIFFB_MNE_INVERSE_SOLUTION, "inverse"),
        (FIFF.FIFFB_MNE_FORWARD_SOLUTION, "forward"),
        (FIFF.FIFFB_MNE_EPOCHS, "epochs"),
        (FIFF.FIFFB_EVOKED, "evoked"),
        (FIFF.FIFFB_RAW_DATA, "raw"),
        (FIFF.FIFFB_CONTINUOUS_DATA, "raw"),
        (FIFF.FIFFB_IAS_RAW_DATA, "raw"),
        (FIFF.FIFFB_MNE_COV, "covariance"),
        (FIFF.FIFFB_BEM, "bem"),
        (FIFF.FIFFB_MNE_SOURCE_SPACE, "source_space"),
        (FIFF.FIFFB_MNE_EVENTS, "events"),
        (FIFF.FIFFB_ISOTRAK, "digitizer"),
        (FIFF.FIFFB_PROJ, "projectors"),
    ):
        if dir_tree_find(tree, block):
            return kind
    return None


def read(path: Path) -> dict | None:
    name = path.name.lower()
    if name.endswith((".fif", ".fiff")):
        kind = fiff_kind(name) or fiff_kind_by_content(path)
        values = read_fiff(path, kind) if kind else None
        return None if values is None else {"kind": kind, **values}
    if name.endswith((".edf", ".bdf", ".vhdr", ".set", ".snirf")):
        try:
            raw = mne.io.read_raw(path, preload=False)
        except Exception:
            return None
        # An EDF+ of annotations only (a hypnogram) has no data channels: no recording to show
        return {"kind": "raw", **raw_values(raw)} if len(raw.ch_names) > 0 else None
    if name.endswith(".surf") or (name[:3] in ("lh.", "rh.") and name[3:] in SURFACES):
        try:
            rr, tris = mne.read_surface(path)
        except Exception:
            return None
        return {"kind": "surface", "vertices": int(len(rr)), "triangles": int(len(tris))}
    if name.endswith(".annot"):
        try:
            labels, ctab, names = nib.freesurfer.read_annot(path)
        except Exception:
            return None
        # The vertices of a label (nibabel: -1 for none) and the labels of the colour table
        return {"kind": "annotation", "vertices": int(len(labels)), "labelled": int((labels >= 0).sum()), "labels": len(names)}
    if name.endswith(".dip"):
        try:
            dip = mne.read_dipole(path)
        except Exception:
            return None
        return {"kind": "dipoles", "count": len(dip.times)}
    if name.endswith(".label"):
        try:
            label = mne.read_label(path)
        except Exception:
            return None
        return {"kind": "label", "vertices": len(label.vertices)}
    if name.endswith(".stc"):
        try:
            stc = mne.read_source_estimate(path)
        except Exception:
            return None
        # MNE-Python reads both hemispheres of <stem>-lh.stc and <stem>-rh.stc; the file holds one
        hemi = 1 if name.endswith("-rh.stc") else 0
        return {"kind": "source_estimate", "sources": len(stc.vertices[hemi]), "times": int(stc.data.shape[1])}
    return None


def raw_values(raw) -> dict:
    return {
        "channels": len(raw.ch_names),
        "sfreq": float(raw.info["sfreq"]),
        "samples": int(raw.n_times),
        "bads": len(raw.info["bads"]),
    }


def read_fiff(path: Path, kind: str) -> dict | None:
    try:
        if kind == "raw":
            # As mne.io.read_raw_fif reads by default: raw data of Internal Active Shielding is refused
            return raw_values(mne.io.read_raw_fif(path, preload=False))
        if kind == "evoked":
            evokeds = mne.read_evokeds(path, baseline=None, proj=False)
            return {
                "sets": len(evokeds),
                "channels": len(evokeds[0].ch_names),
                "sfreq": float(evokeds[0].info["sfreq"]),
                "samples": int(evokeds[0].data.shape[1]),
                "nave": [int(e.nave) for e in evokeds],
                "abs_sum": float(np.abs(evokeds[0].data).sum()),
                "bads": len(evokeds[0].info["bads"]),
            }
        if kind == "epochs":
            epochs = mne.read_epochs(path, preload=False, proj=False)
            return {"epochs": len(epochs), "channels": len(epochs.ch_names), "sfreq": float(epochs.info["sfreq"]),
                    "samples": len(epochs.times)}
        if kind == "covariance":
            cov = mne.read_cov(path)
            return {"channels": int(cov["dim"]), "nfree": int(cov["nfree"]), "bads": len(cov["bads"])}
        if kind == "forward":
            fwd = mne.read_forward_solution(path)
            return {"sources": int(fwd["nsource"]), "channels": int(fwd["nchan"])}
        if kind == "inverse":
            inv = mne.minimum_norm.read_inverse_operator(path)
            return {"sources": int(inv["nsource"]), "channels": int(inv["nchan"])}
        if kind == "source_space":
            src = mne.read_source_spaces(path)
            return {"spaces": len(src), "sources": int(sum(s["nuse"] for s in src))}
        if kind == "bem":
            surfs = mne.read_bem_surfaces(path)
            return {"surfaces": len(surfs), "triangles": [int(len(s["tris"])) for s in surfs]}
        if kind == "bem_solution":
            sol = mne.read_bem_solution(path)
            return {"surfaces": len(sol["surfs"]), "triangles": [int(len(s["tris"])) for s in sol["surfs"]]}
        if kind == "transform":
            trans = mne.read_trans(path)
            return {"from": int(trans["from"]), "to": int(trans["to"])}
        if kind == "events":
            return {"events": int(len(mne.read_events(path)))}
        if kind == "projectors":
            return {"projectors": len(mne.read_proj(path))}
        if kind == "digitizer":
            return {"points": len(mne.channels.read_dig_fif(path).dig)}
    except Exception:
        return None
    return None


def main() -> None:
    root = data_root()
    oracle: dict[str, dict] = {}
    for dataset in DATASETS:
        base = root / dataset
        if not base.is_dir():
            sys.exit(f"{base} is missing")
        for path in sorted(base.rglob("*")):
            if not path.is_file() or any(part.startswith(".") for part in path.relative_to(base).parts):
                continue
            values = read(path)
            if values is not None:
                oracle[path.relative_to(root).as_posix()] = values
    out = Path(__file__).parent / "readers_oracle.json"
    document = {
        "$comment": "Generated by make_readers_oracle.py with MNE-Python " + mne.__version__ + ": what MNE-Python reads "
                    "from the files of its testing and sample data, by MNE-CPP's kind of each file.",
        "mne": mne.__version__,
        "files": oracle,
    }
    out.write_text(json.dumps(document, indent=1, sort_keys=True) + "\n")
    print(f"{len(oracle)} files in {out}")


if __name__ == "__main__":
    np.seterr(all="ignore")
    main()
