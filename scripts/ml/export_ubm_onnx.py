#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Export the encoder of Meta FAIR's Universal Brain Model (UBM) to ONNX, for MNE-CPP's ONNX Runtime backend.

The encoder is built with the MIT-licensed reference code (``universal_brain`` 0.1.1, ``neuraltrain`` 0.5.0) from a
release's ``config.json`` (the four sizes xtiny, tiny, small, base; one encoder per device, EEG or MEG) and exported
with ``torch.onnx.export`` (dynamo, opset of ``ubm_lock.json``). Each file gets its SHA-256, shapes and a parity
check against PyTorch in a JSON file beside it.

Weights and licence (D53)
    By default the encoder keeps the deterministic random initialisation of ``neuraltrain``
    (``load_encoder(load_weights=False, random_init_seed=33)``): the conversion and the C++ runtime path are tested
    exactly as with the trained weights, and nothing under the CC-BY-NC-4.0 licence of the weights is touched. This
    script never downloads weights. A person who has read and accepted the licence of the weights on the Hugging Face
    Hub (``facebook/universal-brain-<size>``) may download ``config.json`` and ``model.safetensors`` into a folder
    and pass it with ``--weights``; the exported file is then a derivative of the weights under CC-BY-NC-4.0 with
    attribution to Meta FAIR, and the licence is written into its metadata.

Shapes
    Batch 1, ``channels`` (EEG 129, MEG 306: the channel counts of pretraining, ``feature_specs`` of the release),
    1600 samples (8 s at 200 Hz, the pretraining window). The reference code computes the patch indices and every
    reshape of its tokenizer from Python integers, so ``torch.export`` specialises batch, channels and samples; a
    dynamic axis would need the tokenizer rewritten. Fewer channels are padded: a channel whose features are all
    -0.1 (NeuralSet's INVALID_VALUE) and whose samples are 0 gives no valid token, takes no part in attention and
    its tokens are 0, as in pretraining (padding to ``feature_specs``); the tokens of the real channels equal those
    of the unpadded input (checked here on every export).

Inputs and outputs
    ``x`` (1, channels, 1600) float32, robust-scaled signals clipped to +/-20 (UniversalBrainPreprocessor of mne_dsp,
    ``universal_brain.load_processor``); ``channel_positions`` (1, channels, 3 or 8) float32, MNI305 metres (MEG:
    position, direction, one-hot magnetometer/gradiometer), -0.1 where unknown or padded; ``tokens``
    (1, channels * 16, dim) float32, one token per channel and 0.5 s, channel-major, 0 for padded channels.

Export patches (applied only while exporting, checked against the unpatched code on every export)
    * ``Transformer.forward`` and ``Attention.forward`` of ``neuraltrain.models._titan``: the reference packs the
      valid tokens of all rows into one sequence (``nonzero``, ``tolist`` of the sequence lengths: data-dependent
      shapes); the export attends within each row with a key mask (scaled dot-product attention, 0 for the invalid
      tokens), which is the same computation for the configurations of the release (no rotary or sinusoidal
      position embedding in the encoder; refused otherwise).
    * ``Patchifier._validated_patch_indices`` of ``neuraltrain.pretrain.patching``: the bounds check of the patch
      indices reads them back (``.item()``); the export skips it, the unpatched run checks it.

Usage (environment of ``ubm_lock.json``)::

    ~/.mnecpp-agent/ubmenv/bin/python scripts/ml/export_ubm_onnx.py --out build/ubm_models
    ~/.mnecpp-agent/ubmenv/bin/python scripts/ml/export_ubm_onnx.py --sizes xtiny --devices eeg --out <dir>
    ~/.mnecpp-agent/ubmenv/bin/python scripts/ml/export_ubm_onnx.py --sizes small --weights <folder> --out <dir>
"""

from __future__ import annotations

import argparse
import contextlib
import hashlib
import json
import shutil
import sys
import time
import warnings
from importlib import metadata
from pathlib import Path
from typing import Iterator

HERE = Path(__file__).resolve().parent
LOCK = json.loads((HERE / "ubm_lock.json").read_text(encoding="utf-8"))
SIZES = tuple(LOCK["configs"])
DEVICES = ("eeg", "meg")
INVALID = -0.1
TOKEN_SAMPLES = 100
PROBE_CHANNELS = {"eeg": 60, "meg": 204}
PROBE_TOLERANCE = 1e-4


def check_environment(strict: bool = True) -> dict[str, str]:
    """@return The installed versions of the locked packages; exits on a mismatch if @p strict."""
    versions = {}
    for package, wanted in LOCK["packages"].items():
        try:
            have = metadata.version(package)
        except metadata.PackageNotFoundError:
            have = "missing"
        if have != wanted and strict:
            raise SystemExit(f"{package} {have}; ubm_lock.json pins {wanted} (install: {LOCK['install']})")
        versions[package] = have
    return versions


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def release_folder(size: str, weights: Path | None = None) -> Path:
    """The folder whose config.json (and, with @p weights, model.safetensors) builds the encoder of @p size.

    Without @p weights only config.json is fetched, at the locked revision, and its SHA-256 checked; the Hub is not
    asked for anything else. With @p weights the folder must hold both files, which the caller obtained after
    accepting their licence.
    """
    config = LOCK["configs"][size]
    if weights is not None:
        for name in ("config.json", "model.safetensors"):
            if not (weights / name).is_file():
                raise SystemExit(f"--weights {weights} has no {name}")
        path = weights / "config.json"
        if not (weights / "model.safetensors").stat().st_size:
            raise SystemExit(f"--weights {weights} has an empty model.safetensors")
    else:
        from huggingface_hub import hf_hub_download

        path = Path(hf_hub_download(config["repo"], "config.json", revision=config["revision"]))
    if sha256(path) != config["sha256"]:
        raise SystemExit(f"{config['repo']}@{config['revision']} config.json differs from ubm_lock.json")
    if weights is not None and sha256(weights / "model.safetensors") != config["weights_sha256"]:
        raise SystemExit(f"model.safetensors differs from {config['repo']}@{config['revision']}. "
                         "Use the pinned checkpoint or update to an exporter that supports this revision.")
    return path.parent


def build_encoder(size: str, device: str, weights: Path | None = None, seed: int = LOCK["export"]["seed"]):
    """@return The PretrainedEncoder of @p device of @p size, in eval mode: the release's weights from @p weights, or
    neuraltrain's deterministic random initialisation with @p seed."""
    import universal_brain  # noqa: F401  (registers the components)
    from neuraltrain.pretrain import encoder as encoder_module

    folder = release_folder(size, weights)
    model = encoder_module.load_encoder(folder, load_weights=weights is not None, random_init_seed=seed, device=device)
    return model.eval()


def file_name(size: str, device: str, weights: Path | None = None, seed: int = LOCK["export"]["seed"]) -> str:
    """@return The ONNX file name: universal-brain-<size>-<device>-fp32.onnx for the release's weights, with
    -seed<seed> for the random initialisation."""
    stem = f"universal-brain-{size}-{device}-fp32"
    return f"{stem}.onnx" if weights is not None else f"{stem}-seed{seed}.onnx"


@contextlib.contextmanager
def export_patches() -> Iterator[None]:
    """The export patches of the module comment, undone on exit."""
    import torch
    import torch.nn.functional as F
    from neuraltrain.models import _titan
    from neuraltrain.pretrain import patching

    def attention_forward(self, x, freqs_cis, mask, positions=None):
        if freqs_cis is not None:
            raise NotImplementedError("the export supports encoders without rotary position embedding")
        q, k, v = (f(x).unflatten(-1, (-1, self.head_dim)).transpose(1, 2) for f in (self.wq, self.wk, self.wv))
        attn_mask = None if mask is None else mask[:, None, None, :]
        out = F.scaled_dot_product_attention(q, k, v, attn_mask=attn_mask, is_causal=self.causal)
        return self.wo(out.transpose(1, 2).flatten(-2))

    def transformer_forward(self, x, mask=None):
        if self.pos_embed not in (None, "none"):
            raise NotImplementedError(f"the export supports encoders without position embedding, not {self.pos_embed}")
        tokens = x
        for layer in self.layers.values():
            tokens = layer(tokens, None, mask, None)
        tokens = self.norm(tokens).to(x.dtype)
        return tokens if mask is None else tokens.masked_fill(~mask[..., None], 0.0)

    def validated_patch_indices(self, data, positions, training):
        indices = self.patch_indices(int(data.tensor.shape[-1]), positions, training)
        return indices.to(device=data.tensor.device, dtype=torch.long)

    saved = (_titan.Attention.forward, _titan.Transformer.forward, patching.Patchifier.__dict__["_validated_patch_indices"])
    _titan.Attention.forward = attention_forward
    _titan.Transformer.forward = transformer_forward
    patching.Patchifier._validated_patch_indices = validated_patch_indices
    try:
        yield
    finally:
        _titan.Attention.forward, _titan.Transformer.forward = saved[0], saved[1]
        patching.Patchifier._validated_patch_indices = saved[2]


def wrapper(encoder):
    """@return A module with forward(x, channel_positions) -> tokens: the encoder's _encode, one sub-batch."""
    import torch

    class UniversalBrainEncoder(torch.nn.Module):
        def __init__(self, encoder) -> None:
            super().__init__()
            self.encoder = encoder

        def forward(self, x, channel_positions):
            return self.encoder._encode(x, channel_positions)

    return UniversalBrainEncoder(encoder).eval()


def pad(x, positions, channels: int):
    """@return @p x and @p positions padded to @p channels: samples 0, features INVALID."""
    import torch

    batch, real, samples = x.shape
    if real > channels:
        raise ValueError(f"{real} channels; the model takes at most {channels}")
    padded_x = x.new_zeros(batch, channels, samples)
    padded_x[:, :real] = x
    padded_positions = positions.new_full((batch, channels, positions.shape[-1]), INVALID)
    padded_positions[:, :real] = positions
    return padded_x, padded_positions


def probe(device: str, channels: int, samples: int):
    """@return A deterministic probe input of @p device: PROBE_CHANNELS channels of clipped noise at positions on a
    sphere of 9 cm, as unpadded (x, positions) of one window."""
    import torch

    generator = torch.Generator().manual_seed(2026)
    real = min(PROBE_CHANNELS[device], channels)
    x = torch.randn(1, real, samples, generator=generator).mul(3.0).clamp(-20.0, 20.0)
    direction = torch.randn(1, real, 3, generator=generator)
    direction = direction / direction.norm(dim=-1, keepdim=True)
    columns = [0.09 * direction]
    if device == "meg":
        columns.append(torch.randn(1, real, 3, generator=generator).cross(direction, dim=-1))
        types = (torch.arange(real) % 3 == 0).float()
        columns += [types[None, :, None], (1.0 - types)[None, :, None]]
    return x, torch.cat(columns, dim=-1)


def export_one(size: str, device: str, out: Path, weights: Path | None = None, seed: int = LOCK["export"]["seed"],
               channels: int | None = None) -> dict:
    """Exports the encoder of @p device of @p size to @p out; @return the record written beside it."""
    import numpy as np
    import onnx
    import onnxruntime
    import torch

    settings = LOCK["export"]
    channels = channels or settings["channels"][device]
    samples = settings["samples"]
    features = settings["features"][device]
    encoder = build_encoder(size, device, weights, seed)
    module = wrapper(encoder)
    x, positions = probe(device, channels, samples)
    padded_x, padded_positions = pad(x, positions, channels)
    real_tokens = x.shape[1] * (samples // TOKEN_SAMPLES)
    with torch.no_grad():
        reference = encoder(x, positions)  # the unpatched public forward, unpadded
        with export_patches():
            patched = module(padded_x, padded_positions)
    patched_error = float((patched[:, :real_tokens] - reference).abs().max())
    padding_max = float(patched[:, real_tokens:].abs().max())
    if patched_error > PROBE_TOLERANCE or padding_max != 0.0:
        raise SystemExit(f"{size} {device}: the patched, padded encoder differs by {patched_error:g} (padding {padding_max:g})")

    out.mkdir(parents=True, exist_ok=True)
    path = out / file_name(size, device, weights, seed)
    started = time.perf_counter()
    with export_patches(), warnings.catch_warnings():
        warnings.simplefilter("ignore")
        torch.onnx.export(module, (padded_x, padded_positions), str(path), dynamo=True, opset_version=settings["opset"],
                          input_names=["x", "channel_positions"], output_names=["tokens"], optimize=True,
                          external_data=False, verbose=False)
    seconds = time.perf_counter() - started

    model = onnx.load(str(path))
    # Torch node diagnostics include absolute workstation paths, line numbers and the invoking module.
    # Keep the model-level provenance below, not the local exporter's Python stack.
    for node in model.graph.node:
        del node.metadata_props[:]
    onnx.checker.check_model(model)
    licence = "CC-BY-NC-4.0" if weights is not None else "none (random initialisation)"
    props = {
        "mne_cpp.model": "universal-brain",
        "mne_cpp.size": size,
        "mne_cpp.device": device,
        "mne_cpp.channels": str(channels),
        "mne_cpp.samples": str(samples),
        "mne_cpp.features": str(features),
        "mne_cpp.weights": f"release {LOCK['configs'][size]['repo']}" if weights is not None else f"random initialisation, seed {seed}",
        "mne_cpp.weights_licence": licence,
        "mne_cpp.code_licence": "MIT (facebookresearch/universal-brain, neuraltrain); export script BSD-3-Clause",
        "mne_cpp.exporter": f"scripts/ml/export_ubm_onnx.py, torch {torch.__version__}, opset {settings['opset']}",
    }
    if weights is not None:
        props["mne_cpp.attribution"] = "Universal Brain Model, Meta FAIR (facebookresearch/universal-brain); converted to ONNX by MNE-CPP"
        props["mne_cpp.weights_sha256"] = LOCK["configs"][size]["weights_sha256"]
    onnx.helper.set_model_props(model, props)
    onnx.save(model, str(path))

    options = onnxruntime.SessionOptions()
    options.intra_op_num_threads = 2
    options.inter_op_num_threads = 1
    session = onnxruntime.InferenceSession(str(path), sess_options=options, providers=["CPUExecutionProvider"])
    tokens = session.run(None, {"x": padded_x.numpy(), "channel_positions": padded_positions.numpy()})[0]
    want = reference.numpy()
    got = tokens[:, :real_tokens]
    cosine = (got * want).sum(-1) / (np.linalg.norm(got, axis=-1) * np.linalg.norm(want, axis=-1))
    record = {
        "file": path.name,
        "bytes": path.stat().st_size,
        "sha256": sha256(path),
        "size": size,
        "device": device,
        "opset": settings["opset"],
        "inputs": {"x": [1, channels, samples], "channel_positions": [1, channels, features]},
        "outputs": {"tokens": list(tokens.shape)},
        "parameters": sum(p.numel() for p in encoder.parameters()),
        "weights": props["mne_cpp.weights"],
        "weights_licence": licence,
        "export_seconds": round(seconds, 1),
        "probe": {
            "channels": int(x.shape[1]),
            "patched_vs_reference_max_abs": patched_error,
            "onnxruntime_vs_pytorch_max_abs": float(np.abs(got - want).max()),
            "onnxruntime_vs_pytorch_max_rel": float(np.abs(got - want).max() / np.abs(want).max()),
            "onnxruntime_vs_pytorch_min_cosine": float(cosine.min()),
            "padding_tokens_max_abs": float(np.abs(tokens[:, real_tokens:]).max()),
        },
        "versions": check_environment(strict=False),
    }
    path.with_suffix(".json").write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
    return record


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--sizes", nargs="+", choices=SIZES, default=list(SIZES))
    parser.add_argument("--devices", nargs="+", choices=DEVICES, default=list(DEVICES))
    parser.add_argument("--out", type=Path, required=True, help="output folder (not in the source tree)")
    parser.add_argument("--seed", type=int, default=LOCK["export"]["seed"], help="seed of the random initialisation")
    parser.add_argument("--weights", type=Path, help="folder with config.json and model.safetensors of ONE size, "
                        "downloaded by a person who accepted their licence (CC-BY-NC-4.0)")
    parser.add_argument("--allow-other-versions", action="store_true", help="export with versions other than the lock")
    args = parser.parse_args()
    check_environment(strict=not args.allow_other_versions)
    if args.weights is not None and len(args.sizes) != 1:
        raise SystemExit("--weights belongs to one size: pass --sizes <size>")
    if shutil.disk_usage(args.out.parent if args.out.parent.exists() else Path.cwd()).free < 2 << 30:
        raise SystemExit("less than 2 GiB free for the exported files")
    for size in args.sizes:
        for device in args.devices:
            record = export_one(size, device, args.out, args.weights, args.seed)
            probe_result = record["probe"]
            print(f"{record['file']}: {record['bytes'] / 2**20:.1f} MiB, {record['parameters']} parameters, "
                  f"ONNX Runtime vs PyTorch max abs {probe_result['onnxruntime_vs_pytorch_max_abs']:.3g}, "
                  f"min cosine {probe_result['onnxruntime_vs_pytorch_min_cosine']:.9f}", flush=True)


if __name__ == "__main__":
    sys.exit(main())
