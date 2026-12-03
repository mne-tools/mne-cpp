# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Tests for scripts/quality/check_static_size.py.
"""The size ratchet of the minimal static acquisition program (G15, T13.7)."""

from __future__ import annotations

import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import check_static_size as size  # noqa: E402

_ROOT = Path(__file__).resolve().parents[3]
_WORKFLOWS = _ROOT / ".github" / "workflows"


class StaticSizeTests(unittest.TestCase):
    def _run(self, root: Path, ceiling: int | None, *extra: str, length: int = 1000) -> tuple[int, str, Path]:
        binary = root / "test_acq_minimal_program"
        binary.write_bytes(b"\0" * length)  # strip refuses it, so the size as built counts
        programs = {"test_acq_minimal_program": {"Linux": {"ceiling_bytes": ceiling}}} if ceiling else {}
        policy = root / "policy.json"
        policy.write_text(json.dumps({"headroom_percent": 5, "programs": programs}))
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = size.main(["--binary", str(binary), "--policy", str(policy), "--platform", "Linux", *extra])
        return status, out.getvalue(), policy

    def test_within_ceiling_plus_headroom_passes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            status, out, _ = self._run(Path(tmp), 960, "--check")
        self.assertEqual(status, 0)
        self.assertIn("1000 bytes, ceiling 960 (+4.2%), limit 1008 with 5% headroom", out)

    def test_growth_beyond_headroom_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            status, out, _ = self._run(Path(tmp), 900, "--check")
        self.assertEqual(status, 1)
        self.assertIn("grew beyond the ceiling plus headroom", out)

    def test_missing_ceiling_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            status, out, _ = self._run(Path(tmp), None, "--check")
        self.assertEqual(status, 1)
        self.assertIn('add "Linux": {"ceiling_bytes": 1000}', out)

    def test_update_only_lowers_the_ceiling(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            _, out, policy = self._run(root, 2000, "--update")
            self.assertIn("lowered the ceiling", out)
            self.assertEqual(json.loads(policy.read_text())["programs"]["test_acq_minimal_program"]["Linux"],
                             {"ceiling_bytes": 1000})
            _, _, policy = self._run(root, 900, "--update")
            self.assertEqual(json.loads(policy.read_text())["programs"]["test_acq_minimal_program"]["Linux"],
                             {"ceiling_bytes": 900})

    def test_record_and_summary(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            record, summary = root / "size.json", root / "summary.md"
            status, _, _ = self._run(root, 1000, "--check", "--record", str(record), "--summary", str(summary))
            self.assertEqual(status, 0)
            self.assertEqual(json.loads(record.read_text())["size"], 1000)
            self.assertIn("| `test_acq_minimal_program` | Linux |", summary.read_text())

    def test_committed_policy_has_a_linux_ceiling(self) -> None:
        policy = json.loads(size.POLICY_FILE.read_text(encoding="utf-8"))
        self.assertIsNotNone(size.ceiling_of(policy, "test_acq_minimal_program", "Linux"))

    def test_ci_builds_statically_and_checks_the_size(self) -> None:
        reusable = (_WORKFLOWS / "_reusable-static.yml").read_text(encoding="utf-8")
        self.assertIn("-DBUILD_SHARED_LIBS=OFF", reusable)
        self.assertIn("python3 scripts/quality/check_static_size.py", reusable)
        for name in ("pull-request.yml", "staging.yml"):
            with self.subTest(workflow=name):
                self.assertIn("uses: ./.github/workflows/_reusable-static.yml",
                              (_WORKFLOWS / name).read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
