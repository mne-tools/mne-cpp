#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""The committed manifest of the Universal Brain Model is what scripts/ml/make_ubm_manifest.py writes from the lock
and the parity oracle, and nothing of it is published before its weights may be: no size, no SHA-256 (D53)."""

from __future__ import annotations

import contextlib
import importlib.util
import io
import json
import runpy
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

_REPO_ROOT = Path(__file__).resolve().parents[3]
_SCRIPT = _REPO_ROOT / "scripts" / "ml" / "make_ubm_manifest.py"


def _load():
    spec = importlib.util.spec_from_file_location("make_ubm_manifest", _SCRIPT)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


class UbmManifestTests(unittest.TestCase):
    def test_seeded_exports_keep_local_measurements_separate(self) -> None:
        generator = _REPO_ROOT / "src/tests/test_ml_ubm_encoder_python/data/make_ubm_encoder_oracle.py"
        # Argument handling needs neither the scientific environment nor a model download.
        with patch.object(sys, "path", sys.path.copy()), patch.dict(sys.modules, {"numpy": object()}):
            module = runpy.run_path(str(generator))
        parse = module["parse_args"]
        cache = Path("build/local-ubm")
        args = parse(["--out", str(cache)])
        self.assertEqual(args.oracle_out, cache / "generated-ubm-encoder-oracle.json")
        self.assertNotEqual(args.oracle_out.resolve(), module["PINNED"])
        for target in (module["PINNED"], cache / "ubm_parity.json"):
            with self.subTest(target=target), contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as error:
                parse(["--out", str(cache), "--sizes", "xtiny", "--oracle-out", str(target)])
            self.assertEqual(error.exception.code, 2)

    def test_local_weights_need_the_pinned_config_for_the_requested_size(self) -> None:
        spec = importlib.util.spec_from_file_location("export_ubm_onnx", _SCRIPT.with_name("export_ubm_onnx.py"))
        module = importlib.util.module_from_spec(spec)
        assert spec.loader is not None
        spec.loader.exec_module(module)
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            (folder / "config.json").write_text("{}", encoding="utf-8")
            weights = folder / "model.safetensors"
            weights.touch()
            with self.assertRaisesRegex(SystemExit, "empty model.safetensors"):
                module.release_folder("xtiny", folder)
            weights.write_bytes(b"not loaded")
            with self.assertRaisesRegex(SystemExit, "config.json differs"):
                module.release_folder("xtiny", folder)
            config = module.LOCK["configs"]["xtiny"]
            config["sha256"] = module.sha256(folder / "config.json")
            config["weights_sha256"] = module.sha256(weights)
            self.assertEqual(module.release_folder("xtiny", folder), folder)
            weights.write_bytes(b"not loaDed")
            with self.assertRaisesRegex(SystemExit, "model.safetensors differs"):
                module.release_folder("xtiny", folder)

    def test_committed_manifest_is_generated(self) -> None:
        module = _load()
        committed = json.loads(module.OUT.read_text(encoding="utf-8"))
        self.assertEqual(committed, module.manifest(), "run scripts/ml/make_ubm_manifest.py")

    def test_nothing_is_published_and_the_licence_needs_a_person(self) -> None:
        manifest = _load().manifest()
        self.assertEqual(manifest["licence"]["id"], "CC-BY-NC-4.0")
        self.assertTrue(manifest["licence"]["requires_acceptance"] and manifest["licence"]["non_commercial"])
        self.assertEqual(len(manifest["models"]), 8)
        for model in manifest["models"]:
            for variant in model["variants"]:
                self.assertFalse(variant["published"])
                self.assertIsNone(variant["sha256"])
                self.assertIsNone(variant["bytes"])
                self.assertTrue(variant["urls"][0].startswith("https://github.com/mne-cpp/models/releases/download/"))


if __name__ == "__main__":
    unittest.main()
