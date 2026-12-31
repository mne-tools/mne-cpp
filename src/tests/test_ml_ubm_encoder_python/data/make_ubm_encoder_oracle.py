#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the oracle of the Universal Brain Model encoder in ONNX Runtime: PyTorch on the MNE sample data.

For EEG and MEG of sample_audvis_raw.fif, the reference processor (universal_brain.load_processor 0.1.1 with NeuralSet
0.5 and MNE-Python 1.13) gives the model inputs of the four windows of the preprocessing oracle
(test_dsp_universal_brain_python/data/ubm_preprocessing_oracle.json); the encoder of each size (xtiny, tiny, small,
base; neuraltrain's deterministic random initialisation, seed 33, no released weights: D53) encodes them in PyTorch
with the unpatched reference code; scripts/ml/export_ubm_onnx.py exports the same encoder to ONNX.

Two outputs:

<out> (default build/dev/ubm_parity; large, never committed)
    ubm_parity.json and, per device, the inputs x and channel_positions, per size the ONNX file and the PyTorch tokens,
    as raw little-endian float32 (C order). test_ml_ubm_encoder_python runs them through ONNX Runtime.
<out>/generated-ubm-encoder-oracle.json
    The versions, windows, input sums, model hashes, token shapes, sums, excerpts and ONNX Runtime comparisons.
    The C++ test always checks the cache against the committed ubm_encoder_oracle.json beside this script.
    Keep the local measurements separate because exports can differ across platforms.

Run in the environment of scripts/ml/ubm_lock.json with the MNE sample data in resources/data/MNE-sample-data:

    ~/.mnecpp-agent/ubmenv/bin/python make_ubm_encoder_oracle.py --out ../../../../build/dev/ubm_parity
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[3]
sys.path.insert(0, str(REPO / "scripts" / "ml"))

import export_ubm_onnx as export  # noqa: E402

RAW = REPO / "resources" / "data" / "MNE-sample-data" / "MEG" / "sample" / "sample_audvis_raw.fif"
PREPROCESSING = REPO / "src" / "tests" / "test_dsp_universal_brain_python" / "data" / "ubm_preprocessing_oracle.json"
PINNED = HERE / "ubm_encoder_oracle.json"
WINDOWS_CPU = HERE / "ubm_encoder_windows_cpu.json"
WINDOW = 8.0
EXCERPT_TOKENS = (0, 1, 15, 16)
EXCERPT_DIMS = 8


def number(value, digits: int = 9) -> float:
    return float(f"{value:.{digits}g}")


def write(path: Path, array: np.ndarray) -> dict:
    """Writes @p array as raw little-endian float32; @return its entry in ubm_parity.json."""
    array = np.ascontiguousarray(array, dtype="<f4")
    array.tofile(path)
    return {"file": path.name, "shape": list(array.shape)}


def sums(array: np.ndarray) -> dict:
    """@return Sum and sum of squares of each window (float64)."""
    flat = array.astype(np.float64).reshape(array.shape[0], -1)
    return {"sum": [number(v, 12) for v in flat.sum(axis=1)], "sum_squares": [number(v, 12) for v in (flat**2).sum(axis=1)]}


def compare(got: np.ndarray, want: np.ndarray) -> dict:
    cosine = (got * want).sum(-1) / (np.linalg.norm(got, axis=-1) * np.linalg.norm(want, axis=-1))
    return {
        "max_abs": number(np.abs(got - want).max(), 6),
        "max_rel": number(np.abs(got - want).max() / np.abs(want).max(), 6),
        "min_cosine": number(cosine.min(), 12),
    }


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--out", type=Path, default=REPO / "build" / "dev" / "ubm_parity")
    parser.add_argument("--sizes", nargs="+", choices=export.SIZES, default=list(export.SIZES))
    parser.add_argument("--oracle-out", type=Path, help="Generated measurements (default: <out>/generated-ubm-encoder-oracle.json).")
    args = parser.parse_args(argv)
    if args.oracle_out is None:
        args.oracle_out = args.out / "generated-ubm-encoder-oracle.json"
    if args.oracle_out.resolve() == (args.out / "ubm_parity.json").resolve():
        parser.error("--oracle-out must differ from the cache manifest ubm_parity.json")
    if args.oracle_out.resolve() in (PINNED.resolve(), WINDOWS_CPU.resolve()) and set(args.sizes) != set(export.SIZES):
        parser.error("a subset of encoder sizes cannot replace the pinned reference")
    return args


def main() -> None:
    args = parse_args()
    versions = export.check_environment()

    import onnxruntime
    import torch
    from universal_brain import load_processor

    starts = [w["start"] for w in json.loads(PREPROCESSING.read_text(encoding="utf-8"))["eeg"]["windows"]]
    args.out.mkdir(parents=True, exist_ok=True)
    settings = export.LOCK["export"]
    cache = {"generator": "make_ubm_encoder_oracle.py", "starts": starts, "devices": {}}
    oracle = {
        "generator": "make_ubm_encoder_oracle.py",
        "versions": versions,
        "recording": "MNE-sample-data/MEG/sample/sample_audvis_raw.fif",
        "starts": starts,
        "window": WINDOW,
        "seed": settings["seed"],
        "opset": settings["opset"],
        "excerpt_tokens": list(EXCERPT_TOKENS),
        "excerpt_dims": EXCERPT_DIMS,
        "devices": {},
    }
    processor_config = export.release_folder("xtiny")
    for device in export.DEVICES:
        inputs = load_processor(processor_config, device=device)(RAW, starts=starts, duration=WINDOW)
        x = inputs["x"].numpy().astype(np.float32)
        positions = inputs["channel_positions"].numpy().astype(np.float32)
        channels = x.shape[1]
        capacity = settings["channels"][device]
        cache_device = {
            "channels": channels,
            "capacity": capacity,
            "x": write(args.out / f"{device}_x.f32", x),
            "channel_positions": write(args.out / f"{device}_channel_positions.f32", positions),
            "sizes": {},
        }
        oracle_device = {"channels": channels, "capacity": capacity, "x": sums(x), "channel_positions": sums(positions), "sizes": {}}
        for size in args.sizes:
            encoder = export.build_encoder(size, device)
            with torch.no_grad():
                tokens = encoder(torch.from_numpy(x), torch.from_numpy(positions)).numpy()
            record = export.export_one(size, device, args.out)
            options = onnxruntime.SessionOptions()
            options.intra_op_num_threads = 2
            options.inter_op_num_threads = 1
            session = onnxruntime.InferenceSession(str(args.out / record["file"]), sess_options=options, providers=["CPUExecutionProvider"])
            onnx_tokens = []
            for w in range(x.shape[0]):
                padded_x, padded_positions = export.pad(torch.from_numpy(x[w : w + 1]), torch.from_numpy(positions[w : w + 1]), capacity)
                result = session.run(None, {"x": padded_x.numpy(), "channel_positions": padded_positions.numpy()})[0]
                onnx_tokens.append(result[0, : tokens.shape[1]])
            cache_device["sizes"][size] = {"model": record["file"], "tokens": write(args.out / f"{size}_{device}_tokens.f32", tokens)}
            oracle_device["sizes"][size] = {
                "model": record["file"],
                "model_sha256": record["sha256"],
                "model_bytes": record["bytes"],
                "parameters": record["parameters"],
                "tokens_shape": list(tokens.shape),
                "tokens": sums(tokens),
                "excerpt": [[[number(v) for v in tokens[w, t, :EXCERPT_DIMS]] for t in EXCERPT_TOKENS] for w in range(x.shape[0])],
                "onnxruntime_python": compare(np.stack(onnx_tokens), tokens),
                "probe": record["probe"],
            }
            print(f"{size} {device}: tokens {tokens.shape}, ONNX Runtime (Python) {oracle_device['sizes'][size]['onnxruntime_python']}", flush=True)
        cache["devices"][device] = cache_device
        oracle["devices"][device] = oracle_device
    args.oracle_out.write_text(json.dumps(oracle, separators=(",", ":")) + "\n", encoding="utf-8")
    (args.out / "ubm_parity.json").write_text(json.dumps(cache, indent=1) + "\n", encoding="utf-8")
    print(f"wrote {args.out} and {args.oracle_out} ({args.oracle_out.stat().st_size / 1024:.0f} KiB)")


if __name__ == "__main__":
    main()
