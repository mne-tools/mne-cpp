#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of read_eog_regression and write_eog_regression (TASK 29, T29.2).

Fits mne.preprocessing.EOGRegression (default picks: the good data channels; picks_artifact "eog") on 4 s of
the MNE sample data (two gradiometers, a magnetometer, three EEG channels with their average reference applied,
EOG 061), saves it (eog_regression.h5) and writes:

- eog_data.h5 (h5io): the channel names and the data the model was fitted on, and MNE-Python's apply() of the
  model to them (applied);
- eog_oracle.json: what read_eog_regression reads (coef_, the data and artifact channels, info_).

MNE-Python bug (1.13.2): read_eog_regression leaves info_ the dict h5io read, so apply() of a model read from a
file fails ("info must be an int or Info, got <class 'dict'>"). read_model() restores info_ as mne.Info, which is
what the fix does and what MNE-CPP's read_eog_regression does; the oracle records the error of the unfixed reader.

``--verify`` loads the models MNE-CPP wrote (mnecpp_*.h5, written by test_dsp_eog_regression_io_python when
MNE_CPP_EOG_FIXTURE_DIR names this directory) with read_eog_regression, applies each to the same data and
writes mnecpp_written_applied.h5 (h5io) and mnecpp_written_oracle.json.

Run from this directory with the pinned reference environment and the MNE sample data:

    python make_eog_regression_oracle.py            # the model, eog_data.h5 and eog_oracle.json
    python make_eog_regression_oracle.py --verify   # what MNE-Python reads from the files MNE-CPP wrote
"""

import argparse
import json
import sys
from pathlib import Path

import h5io
import mne
import numpy as np
from mne.preprocessing import EOGRegression, read_eog_regression

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
PICKS = ["MEG 0113", "MEG 0112", "MEG 0111", "EEG 001", "EEG 002", "EEG 003", "EOG 061"]


def load_raw():
    sample = Path(mne.datasets.sample.data_path(download=False))
    raw = mne.io.read_raw_fif(sample / "MEG" / "sample" / "sample_audvis_raw.fif").crop(10, 14).load_data()
    raw.pick(PICKS)
    with raw.info._unlock():  # keep the files small
        raw.info["hpi_meas"] = []
        raw.info["hpi_results"] = []
        raw.info["events"] = []
        raw.info["acq_pars"] = None
        raw.info["dig"] = raw.info["dig"][:10]
    raw.del_proj()
    raw.set_eeg_reference(projection=True)
    raw.apply_proj()
    return raw


def read_model(path):
    """read_eog_regression with info_ restored as mne.Info (the fix of the bug above)."""
    model = read_eog_regression(path)
    model.info_ = mne.Info(model.info_)
    return model


def describe(model):
    return {"coef_": {"shape": list(model.coef_.shape), "data": model.coef_.ravel().tolist()},
            "targets": [model.info_["ch_names"][i] for i in
                        mne._fiff.pick._picks_to_idx(model.info_, model.picks, none="data", exclude=model.exclude)],
            "artifacts": [model.info_["ch_names"][i] for i in
                          mne._fiff.pick._picks_to_idx(model.info_, model.picks_artifact)],
            "ch_names": list(model.info_["ch_names"]), "sfreq": float(model.info_["sfreq"]),
            "projs": [p["desc"] for p in model.info_["projs"]]}


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--verify", action="store_true", help="read the models MNE-CPP wrote with MNE-Python")
    args = parser.parse_args()
    raw = load_raw()
    if args.verify:
        files = sorted(HERE.glob("mnecpp_*.h5"))
        files = [f for f in files if f.name != "mnecpp_written_applied.h5"]
        if not files:
            sys.exit("no mnecpp_*.h5 here: run test_dsp_eog_regression_io_python with MNE_CPP_EOG_FIXTURE_DIR set")
        oracle = {"generator": "make_eog_regression_oracle.py --verify", "mne": mne.__version__, "models": {}}
        applied = {}
        for path in files:
            model = read_model(path)
            oracle["models"][path.name] = describe(model)
            applied[path.stem] = model.apply(raw.copy()).get_data()
        h5io.write_hdf5(HERE / "mnecpp_written_applied.h5", applied, title="h5io", overwrite=True)
        (HERE / "mnecpp_written_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")
        return
    model = EOGRegression().fit(raw)
    model.save(HERE / "eog_regression.h5", overwrite=True)
    try:
        read_eog_regression(HERE / "eog_regression.h5").apply(raw.copy())
        unfixed = "applied"
    except TypeError as err:
        unfixed = str(err)
    model = read_model(HERE / "eog_regression.h5")
    h5io.write_hdf5(HERE / "eog_data.h5", {"ch_names": list(raw.ch_names), "data": raw.get_data(),
                                          "applied": model.apply(raw.copy()).get_data()},
                    title="h5io", overwrite=True)
    oracle = {"generator": "make_eog_regression_oracle.py", "mne": mne.__version__, "model": describe(model),
              "mne_python_read_model_apply": unfixed}
    (HERE / "eog_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
