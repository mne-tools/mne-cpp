#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Read the files written by the conversion tools with MNE-Python and compare them with the oracle.

test_tool_conversion_extended runs mne_ctf2fiff, mne_convert_ctf_markers, mne_kit2fiff, mne_tufts2fiff,
mne_ctf_dig2fiff, mne_convert_lspcov and mne_make_cor_set; with MNE_CPP_CONVERSION_FIXTURE_DIR set to this directory
it copies their outputs here as mnecpp_*. This script reads them with MNE-Python (read_raw_fif, read_events,
read_dig_fif, read_dig_hpts, read_cov and the FIFF tag reader), compares what it reads with conversion_oracle.json
(make_conversion_fixtures.py: what mne.io.read_raw_ctf and the other MNE-Python readers give for the inputs) and,
if everything agrees, writes readback_oracle.json with the SHA-256 of every file it read. The test then checks that
the tools still write these files. Run from this directory in the pinned reference environment:

    MNE_CPP_CONVERSION_FIXTURE_DIR=$PWD <build>/tests/test_tool_conversion_extended
    python make_readback_oracle.py

It exits with 1 and lists every mismatch, or prints "OK".
"""

import hashlib
import json
import sys
from pathlib import Path

import numpy as np

import mne
from mne._fiff.open import fiff_open
from mne._fiff.tag import read_tag
from mne._fiff.tree import dir_tree_find
from mne.io.constants import FIFF

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

HERE = Path(__file__).resolve().parent
FILES = ["mnecpp_ctf_raw.fif", "mnecpp_ctf-eve.txt", "mnecpp_kit_raw.fif", "mnecpp_tufts_raw.fif",
         "mnecpp_synth-dig.fif", "mnecpp_dig.hpts", "mnecpp_lspcov-cov.fif", "mnecpp_cor.fif"]
oracle = json.loads((HERE / "conversion_oracle.json").read_text())
failures = []


def out(name):
    return HERE / f"mnecpp_{name}"


def check(name, ok):
    if not ok:
        failures.append(name)


def close(a, b, rtol=1e-6, atol=0.0):
    return np.allclose(np.asarray(a, float), np.asarray(b, float), rtol=rtol, atol=atol)


# mne_ctf2fiff: data and channel kinds as mne.io.read_raw_ctf gives them
raw = mne.io.read_raw_fif(out("ctf_raw.fif"), preload=True, verbose="error")
ctf = oracle["ctf"]
check("ctf names", raw.ch_names == ctf["ch_names"])
check("ctf sfreq", raw.info["sfreq"] == ctf["sfreq"])
check("ctf kinds", [ch["kind"] for ch in raw.info["chs"]] == ctf["kinds"])
check("ctf data", close(raw.get_data(), ctf["data"], atol=1e-20))

# mne_convert_ctf_markers: the events of the read_raw_ctf annotations
events = mne.read_events(out("ctf-eve.txt"))
check("ctf events", events[:, [0, 2]].tolist() == oracle["ctf_markers"]["events"])

# mne_kit2fiff
raw = mne.io.read_raw_fif(out("kit_raw.fif"), preload=True, verbose="error")
kit = oracle["kit"]
check("kit data", close(raw.get_data(), kit["data"]))
check("kit dev_head_t", close(raw.info["dev_head_t"]["trans"], kit["dev_head_t"], rtol=0, atol=1e-6))
check("kit stim", raw.info["chs"][161]["kind"] == FIFF.FIFFV_STIM_CH)

# mne_tufts2fiff
raw = mne.io.read_raw_fif(out("tufts_raw.fif"), preload=True, verbose="error")
tufts = oracle["tufts"]
check("tufts names", raw.ch_names == tufts["names"])
check("tufts sfreq", raw.info["sfreq"] == tufts["sfreq"])
check("tufts data", close(raw.get_data(), tufts["data"]))
check("tufts dig", close([d["r"] for d in raw.info["dig"]], tufts["positions"], rtol=0, atol=1e-7))

# mne_ctf_dig2fiff, FIFF and hpts output
dig = oracle["ctf_dig"]
montage = mne.channels.read_dig_fif(out("synth-dig.fif"))
check("dig fif", close([d["r"] for d in montage.dig], dig["head"], rtol=0, atol=1e-6))
check("dig fif kinds", [int(d["kind"]) for d in montage.dig] == dig["kinds"])
pos = montage.get_positions()
check("dig fif nasion", close(pos["nasion"], dig["head"][0], rtol=0, atol=1e-6))
check("dig fif lpa", close(pos["lpa"], dig["head"][1], rtol=0, atol=1e-6))
check("dig fif rpa", close(pos["rpa"], dig["head"][2], rtol=0, atol=1e-6))
pos = mne.channels.read_dig_hpts(out("dig.hpts")).get_positions()
check("dig hpts nasion", close(pos["nasion"], dig["head"][0], rtol=0, atol=1e-4))
check("dig hpts lpa", close(pos["lpa"], dig["head"][1], rtol=0, atol=1e-4))

# mne_convert_lspcov
cov = mne.read_cov(out("lspcov-cov.fif"), verbose="error")
check("cov names", cov.ch_names == oracle["lspcov"]["names"])
check("cov data", close(cov.data, oracle["lspcov"]["cov"]))

# mne_make_cor_set
fid, tree, _ = fiff_open(out("cor.fif"))
with fid:
    mri = dir_tree_find(tree, FIFF.FIFFB_MRI)[0]
    tags = {}
    slices = []
    for ent in mri["directory"]:
        tag = read_tag(fid, ent.pos)
        if ent.kind == FIFF.FIFF_MRI_PIXEL_DATA:
            slices.append(np.frombuffer(tag.data, np.uint8).tolist())
        else:
            tags[ent.kind] = tag.data
uchar = oracle["mgh"]["uchar"]
check("cor dims", [int(np.asarray(tags[k]).ravel()[0]) for k in (FIFF.FIFF_MRI_WIDTH, FIFF.FIFF_MRI_HEIGHT,
                                                                   FIFF.FIFF_MRI_DEPTH)] == uchar["shape"])
check("cor slices", slices == uchar["slices"])
trans = tags[FIFF.FIFF_COORD_TRANS]
check("cor trans frames", (trans["from"], trans["to"]) == (FIFF.FIFFV_MNE_COORD_MRI_VOXEL, FIFF.FIFFV_COORD_MRI))
check("cor trans", close(trans["trans"], oracle["cor"]["vox2mri"], rtol=0, atol=1e-7))

for failure in failures:
    print(f"MISMATCH: {failure}")
if failures:
    sys.exit("FAILED: readback_oracle.json not written")
readback = {"generator": "make_readback_oracle.py", "mne": mne.__version__,
            "files": {name: {"sha256": hashlib.sha256((HERE / name).read_bytes()).hexdigest()} for name in FILES}}
(HERE / "readback_oracle.json").write_text(json.dumps(readback, indent=1) + "\n", encoding="utf-8")
print("OK")
