# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Tests for scripts/doxy2mdx/run_examples.py.
"""Tests for the example runner that collects the gallery's console output."""

from __future__ import annotations

import contextlib
import importlib.util
import io
import os
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
SPEC = importlib.util.spec_from_file_location("run_examples", REPO_ROOT / "scripts/doxy2mdx/run_examples.py")
runner = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(runner)


class RunTests(unittest.TestCase):
    @unittest.skipIf(os.name == "nt", "pseudo-terminals are POSIX only")
    def test_output_keeps_the_order_of_stdout_and_stderr(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            binary = root / "ex_order"
            binary.write_text(f"#!{sys.executable}\nimport sys\nprint('one')\n"
                              "sys.stderr.write('two\\n')\nprint('three')\n", encoding="utf-8")
            binary.chmod(0o755)
            ok, message = runner.run("ex_order", binary, root, root / "out")
            self.assertTrue(ok, message)
            output = (root / "out" / "ex_order" / "output.txt").read_text(encoding="utf-8")
            self.assertEqual(output, "one\ntwo\nthree\n")

    @unittest.skipIf(os.name == "nt", "pseudo-terminals are POSIX only")
    def test_check_fails_on_placement_records_and_warnings(self):
        """--check runs placement.py: a record without expected anatomy and an unlisted placement warning fail the run."""
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            _png(root / "figure.png", 400, 300, "A caption", gradient=True)
            binary = root / "ex_placement_fixture"
            binary.write_text(f"#!{sys.executable}\nimport os, shutil\nout = os.environ['MNE_CPP_FIGURE_DIR']\n"
                              f"shutil.copy({str(root / 'figure.png')!r}, os.path.join(out, '01_field.png'))\n"
                              "open(os.path.join(out, '01_field.placement.json'), 'w').write('{\"frame\": \"mri\", \"points\": []}')\n"
                              "print('[placement/missing-transform] MEG/head coordinate transformation not found.')\n", encoding="utf-8")
            binary.chmod(0o755)
            stdout = io.StringIO()
            with contextlib.redirect_stdout(stdout):
                result = runner.main(["ex_placement_fixture", "--bin", str(root), "--out", str(root / "out"), "--check"])
            self.assertEqual(result, 1)
            report = stdout.getvalue()
            self.assertIn("FAIL ex_placement_fixture", report)
            self.assertIn("has a placement record but no expectation", report)
            self.assertIn("[placement/missing-transform], not expected", report)
            self.assertTrue((root / "out" / "ex_placement_fixture" / "01_field.placement.json").is_file())

    def test_figure_rules_of_g11(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            good = root / "01_good.png"
            _png(good, 400, 300, "A caption", gradient=True)
            self.assertEqual(runner.figure_problems(good), [])
            small = root / "02_small.png"
            _png(small, 200, 100, "Small", gradient=True)
            self.assertIn("smaller than 400 x 300", " ".join(runner.figure_problems(small)))
            uniform = root / "03_uniform.png"
            _png(uniform, 400, 300, "Uniform")
            self.assertIn("blank", " ".join(runner.figure_problems(uniform)))
            bare = root / "04_bare.png"
            _png(bare, 400, 300, "", gradient=True)
            self.assertIn("no caption", " ".join(runner.figure_problems(bare)))
            broken = root / "05_broken.png"
            broken.write_bytes(b"not a png")
            self.assertTrue(runner.figure_problems(broken))


def _png(path: Path, width: int, height: int, caption: str, gradient: bool = False) -> None:
    """An RGB PNG, white or with a horizontal grey gradient, with *caption* as its Description chunk."""
    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    row = bytes(v for x in range(width) for v in ((x * 255 // width,) * 3 if gradient else (255, 255, 255)))
    raw = b"".join(b"\x00" + row for _ in range(height))
    text = chunk(b"tEXt", b"Description\x00" + caption.encode("latin-1")) if caption else b""
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
                     + text + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


if __name__ == "__main__":
    unittest.main()
