#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of a head digitization (test_acq_fiff_head_digitization, the workflow scenario
mne-digitize/digitize-head).

The digitization of the MNE sample subject (MEG/sample/sample_audvis_raw.fif: 3 fiducials, 4 HPI coils, 78 head shape
points, 61 EEG electrodes, all in head coordinates) is the head a simulated stylus digitizes; the oracle holds what
MNE-Python and MNE-BIDS make of it:

- "sample": the points as mne.channels.read_dig_fif reads them, in their order, as [kind, ident, x, y, z] in metres,
  with the frame and the names of the EEG electrodes ("EEG000" ... "EEG060", the reference first);
- "make_dig_montage": the same points through mne.channels.make_dig_montage(nasion, lpa, rpa, hpi, hsp, ch_pos,
  coord_frame="head"), whose order and idents a HeadDigitization's dig() follows;
- "labels": the head positions in millimetres of the points the scenario checks, by the label MNE-CPP gives them;
- "ras_to_neuromag": mne.transforms.get_ras_to_neuromag_trans on five fiducial triplets drawn from a seed;
- "colin27_1020": mne.channels.make_standard_montage("colin27_1020") moved into its head frame by
  mne.channels.montage.transform_to_head: the electrodes and the fiducials LPA, nasion, RPA;
- "bids_eeg": what mne_bids.write_raw_bids writes for an EEG recording with this digitization (BrainVision, subject
  01, session 01): the rows of *_space-CapTrak_electrodes.tsv as text and *_space-CapTrak_coordsystem.json; the
  reference EEG000 is no channel of the recording there, so MNE-BIDS lists EEG001 ... EEG060;
- "bids_meg": the *_coordsystem.json mne_bids.write_raw_bids writes for the sample recording itself (FIF).

Run from this directory with the pinned reference environment (reference_lock.json) plus mne-bids and the MNE sample
data in resources/data/MNE-sample-data: python make_digitize_oracle.py
"""

import json
import sys
import tempfile
from pathlib import Path

import numpy as np

import mne
from mne.channels.montage import transform_to_head
from mne.transforms import get_ras_to_neuromag_trans

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

import mne_bids  # noqa: E402

HERE = Path(__file__).resolve().parent
SAMPLE = Path(__file__).resolve().parents[4] / "resources" / "data" / "MNE-sample-data" / "MEG" / "sample" / "sample_audvis_raw.fif"
FIDUCIAL_LABELS = {1: "LPA", 2: "Nasion", 3: "RPA"}


def floats(values):
    return [float(v) for v in values]


def point_rows(dig):
    return [[int(d["kind"]), int(d["ident"])] + floats(d["r"]) for d in dig]


def label_of(kind, ident):
    if kind == 1:
        return FIDUCIAL_LABELS[ident]
    if kind == 2:
        return f"HPI {ident}"
    if kind == 3:
        return f"EEG{ident:03d}"
    return f"Extra {ident}"


montage = mne.channels.read_dig_fif(SAMPLE)
dig = montage.dig
assert all(int(d["coord_frame"]) == mne.io.constants.FIFF.FIFFV_COORD_HEAD for d in dig)
pos = montage.get_positions()
hpi = [d["r"] for d in dig if d["kind"] == mne.io.constants.FIFF.FIFFV_POINT_HPI]
made = mne.channels.make_dig_montage(ch_pos=pos["ch_pos"], nasion=pos["nasion"], lpa=pos["lpa"], rpa=pos["rpa"],
                                     hsp=pos["hsp"], hpi=np.array(hpi), coord_frame="head")

oracle = {
    "mne_python": mne.__version__,
    "mne_bids": mne_bids.__version__,
    "sample": {
        "file": "resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif",
        "coord_frame": "head",
        "points": point_rows(dig),
        "ch_names": list(montage.ch_names),
    },
    "make_dig_montage": {"points": point_rows(made.dig)},
}

# The positions the scenario checks, in millimetres
labels = {}
for d in dig:
    label = label_of(int(d["kind"]), int(d["ident"]))
    labels[label] = {"position_mm": [float(v) * 1000.0 for v in d["r"]]}
oracle["labels"] = {name: labels[name] for name in ("LPA", "Nasion", "RPA", "HPI 1", "HPI 2", "HPI 4", "EEG000", "EEG001", "EEG005", "EEG060", "Extra 1", "Extra 78")}
oracle["counts"] = {"fiducials": 3, "hpi": len(hpi), "eeg": len(montage.ch_names), "head_shape": len(pos["hsp"]), "total": len(dig)}

# get_ras_to_neuromag_trans on fiducials of heads turned and moved anyhow
rng = np.random.default_rng(25)
cases = []
for _ in range(5):
    nasion, lpa, rpa = (rng.normal(size=3) * 0.1 for _ in range(3))
    cases.append({"nasion": floats(nasion), "lpa": floats(lpa), "rpa": floats(rpa),
                  "trans": [floats(row) for row in get_ras_to_neuromag_trans(nasion, lpa, rpa)]})
oracle["ras_to_neuromag"] = cases

standard = transform_to_head(mne.channels.make_standard_montage("colin27_1020"))
standard_pos = standard.get_positions()
oracle["colin27_1020"] = {
    "ch_names": list(standard.ch_names),
    "head": [floats(standard_pos["ch_pos"][name]) for name in standard.ch_names],
    "fiducials": [floats(standard_pos["lpa"]), floats(standard_pos["nasion"]), floats(standard_pos["rpa"])],
}

with tempfile.TemporaryDirectory() as tmp:
    # EEG: a recording of the sample's electrodes with the whole digitization; EEG000, the reference, is no channel
    # (MNE-Python keeps it as the reference position of the channels), so MNE-BIDS lists the other 60
    channels = [name for name in montage.ch_names if name != "EEG000"]
    info = mne.create_info(channels, 100.0, "eeg")
    raw = mne.io.RawArray(np.zeros((len(channels), 100)), info)
    raw.set_montage(made)
    eeg_path = mne_bids.BIDSPath(subject="01", session="01", task="digitize", datatype="eeg", root=Path(tmp) / "eeg")
    mne_bids.write_raw_bids(raw, eeg_path, format="BrainVision", allow_preload=True, overwrite=True)
    folder = Path(tmp) / "eeg" / "sub-01" / "ses-01" / "eeg"
    electrodes = folder / "sub-01_ses-01_space-CapTrak_electrodes.tsv"
    coordsystem = folder / "sub-01_ses-01_space-CapTrak_coordsystem.json"
    oracle["bids_eeg"] = {
        "electrodes_file": electrodes.name,
        "coordsystem_file": coordsystem.name,
        "electrodes_tsv": electrodes.read_text(encoding="utf-8").splitlines(),
        "coordsystem": json.loads(coordsystem.read_text(encoding="utf-8")),
    }

    # MEG: the sample recording itself, a second of it
    sample_raw = mne.io.read_raw_fif(SAMPLE).crop(0.0, 1.0).load_data()
    meg_path = mne_bids.BIDSPath(subject="01", session="01", task="digitize", datatype="meg", root=Path(tmp) / "meg")
    mne_bids.write_raw_bids(sample_raw, meg_path, format="FIF", allow_preload=True, overwrite=True)
    meg_coordsystem = Path(tmp) / "meg" / "sub-01" / "ses-01" / "meg" / "sub-01_ses-01_coordsystem.json"
    oracle["bids_meg"] = {
        "coordsystem_file": meg_coordsystem.name,
        "coordsystem": json.loads(meg_coordsystem.read_text(encoding="utf-8")),
    }

(HERE / "digitize_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")
print(f"wrote {HERE / 'digitize_oracle.json'}: {len(dig)} points")
