#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the model manifest of the Universal Brain Model, resources/models/universal-brain.json.

The manifest (schema mne-cpp.model-manifest/1, read by mne::ModelManifest) lists the eight encoders (xtiny, tiny,
small, base; EEG and MEG) with their tensors, preprocessing, parity and the ONNX file each will be published as, under
the planned URL of the models repository of the GitHub organisation mne-cpp (D52). The files are not published yet:
the released weights (CC-BY-NC-4.0) have not been converted, since nobody may accept their licence for MNE-CPP's
agents (D53), so the variants have no size and no SHA-256 and the store refuses to install them. A person who
accepted the licence converts them with export_ubm_onnx.py --weights and enters sizes, SHA-256 and published: true.

Shapes, parameter counts and parity come from ubm_lock.json and the committed oracle of the ONNX conversion
(src/tests/test_ml_ubm_encoder_python/data/ubm_encoder_oracle.json), measured with the random initialisation.

    python3 scripts/ml/make_ubm_manifest.py            # write
    python3 scripts/ml/make_ubm_manifest.py --check    # fail if the committed manifest differs
"""

import argparse
import json
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
LOCK = json.loads((HERE / "ubm_lock.json").read_text(encoding="utf-8"))
ORACLE = REPO / "src" / "tests" / "test_ml_ubm_encoder_python" / "data" / "ubm_encoder_oracle.json"
OUT = REPO / "resources" / "models" / "universal-brain.json"
VERSION = LOCK["packages"]["universal-brain"]
RELEASE = f"https://github.com/mne-cpp/models/releases/download/universal-brain-{VERSION}"
DEVICES = {
    "eeg": {
        "title": "EEG",
        "features": "position (x, y, z)",
        "unit": "m",
        "preprocessing": "universal-brain-eeg-200hz",
    },
    "meg": {
        "title": "MEG",
        "features": "position (x, y, z), direction (unit vector), type (one-hot magnetometer, gradiometer)",
        "unit": "m (position), 1 (direction, type)",
        "preprocessing": "universal-brain-meg-200hz",
    },
}


def model(size: str, device: str, oracle: dict) -> dict:
    settings = LOCK["export"]
    channels = settings["channels"][device]
    samples = settings["samples"]
    features = settings["features"][device]
    entry = oracle["devices"][device]["sizes"][size]
    width = entry["tokens_shape"][2]
    tokens = channels * samples // 100
    measured = entry["onnxruntime_python"]
    stem = f"universal-brain-{size}-{device}-fp32"
    return {
        "id": f"universal-brain-{size}-{device}",
        "title": f"Universal Brain Model {size}, {DEVICES[device]['title']} encoder",
        "description": (f"Encodes 8-s windows of {DEVICES[device]['title']} at 200 Hz into one {width}-dimensional token per channel and 0.5 s "
                        f"(Meta FAIR, universal_brain {VERSION})."),
        "task": "feature-extraction",
        "parameters": entry["parameters"],
        "preprocessing": DEVICES[device]["preprocessing"],
        "inputs": [
            {
                "name": "x",
                "shape": [1, channels, samples],
                "element": "float32",
                "axes": ["batch", "channel", "sample"],
                "unit": "1 (robust-scaled per channel, clipped to +/-20)",
                "coordinate_frame": "",
                "description": (f"8 s at 200 Hz after mne::UniversalBrainPreprocessor; fewer than {channels} channels are padded with 0 "
                                "(with channel_positions -0.1, which the model treats as no channel)"),
            },
            {
                "name": "channel_positions",
                "shape": [1, channels, features],
                "element": "float32",
                "axes": ["batch", "channel", "feature"],
                "unit": DEVICES[device]["unit"],
                "coordinate_frame": "MNI305",
                "description": f"Per channel: {DEVICES[device]['features']}; -0.1 in every feature where unknown or padded",
            },
        ],
        "outputs": [
            {
                "name": "tokens",
                "shape": [1, tokens, width],
                "element": "float32",
                "axes": ["batch", "token", "feature"],
                "unit": "1",
                "coordinate_frame": "",
                "description": "Channel-major: token c * 16 + t is channel c in the t-th 0.5 s; 0 for padded channels",
            }
        ],
        "parity": {
            "reference": (f"PyTorch {LOCK['packages']['torch']}, universal_brain {VERSION}, neuraltrain {LOCK['packages']['neuraltrain']}; "
                          f"ONNX Runtime {oracle['versions']['onnxruntime']}, opset {oracle['opset']}"),
            "inputs": "4 windows of 8 s of MNE-sample-data/MEG/sample/sample_audvis_raw.fif, universal_brain.load_processor",
            "weights": f"random initialisation, seed {oracle['seed']} (conversion and runtime parity only; not pretrained accuracy)",
            "max_abs": 2e-5,
            "min_cosine": 0.99999,
            "measured": {
                "onnxruntime_max_abs": measured["max_abs"],
                "onnxruntime_max_rel": measured["max_rel"],
                "onnxruntime_min_cosine": measured["min_cosine"],
            },
        },
        "variants": [
            {
                "file": f"{stem}.onnx",
                "format": "onnx",
                "backend": "onnx",
                # Core ML runs the file within 4e-4 of PyTorch but is slower than one CPU core except for xtiny EEG and
                # runs out of memory for MEG small and base on 16 GB (doc/dev-notes/ubm-encoder-benchmark.md)
                "devices": ["cpu"],
                "precision": "float32",
                "urls": [f"{RELEASE}/{stem}.onnx"],
                "bytes": None,
                "sha256": None,
                "published": False,
            }
        ],
    }


def manifest() -> dict:
    oracle = json.loads(ORACLE.read_text(encoding="utf-8"))
    return {
        "schema": "mne-cpp.model-manifest/1",
        "id": "universal-brain",
        "version": VERSION,
        "title": "Universal Brain Model",
        "publisher": "Meta FAIR",
        "homepage": "https://github.com/facebookresearch/universal-brain",
        "licence": {
            "id": "CC-BY-NC-4.0",
            "url": "https://creativecommons.org/licenses/by-nc/4.0/",
            "notice": ("Universal Brain Model by Meta FAIR (facebookresearch/universal-brain, huggingface.co/facebook/universal-brain-<size>), "
                       "weights under the Creative Commons Attribution-NonCommercial 4.0 International licence. Converted to ONNX by MNE-CPP "
                       "(scripts/ml/export_ubm_onnx.py); the converted files are adaptations under the same licence. Non-commercial use only; "
                       "results made with the model carry its id and licence."),
            "non_commercial": True,
            "requires_acceptance": True,
        },
        "code_licence": {
            "id": "MIT AND BSD-3-Clause",
            "url": "https://github.com/facebookresearch/universal-brain/blob/main/LICENSE",
            "notice": "Model code MIT (universal_brain, neuraltrain); MNE-CPP's export script and runtime BSD-3-Clause.",
            "non_commercial": False,
            "requires_acceptance": False,
        },
        "models": [model(size, device, oracle) for device in DEVICES for size in LOCK["configs"]],
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    text = json.dumps(manifest(), indent=2) + "\n"
    if args.check:
        if not OUT.is_file() or OUT.read_text(encoding="utf-8") != text:
            print(f"{OUT} is not what make_ubm_manifest.py writes; run it", file=sys.stderr)
            return 1
        return 0
    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_text(text, encoding="utf-8")
    print(f"wrote {OUT}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
