#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    2.4.0
# @date     September, 2026
#
#
# @brief    Tests for the parity evidence baseline.
"""Tests for ``scripts/quality/audit_parity_baseline.py``."""

from __future__ import annotations

import importlib.util
import json
import re
import sys
import tempfile
import unittest
from pathlib import Path

_SCRIPT_PATH = Path(__file__).resolve().parents[1] / "audit_parity_baseline.py"
_spec = importlib.util.spec_from_file_location("audit_parity_baseline", _SCRIPT_PATH)
assert _spec is not None and _spec.loader is not None
audit = importlib.util.module_from_spec(_spec)
sys.modules["audit_parity_baseline"] = audit
_spec.loader.exec_module(audit)


class ClassifierTests(unittest.TestCase):
    def classify(self, sources: dict[str, str]) -> dict[str, str]:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            for name, text in sources.items():
                (root / name).mkdir()
                (root / name / f"{name}.cpp").write_text(text, encoding="utf-8")
            return audit.test_evidence(root)

    def test_levels(self) -> None:
        levels = self.classify({
            "test_static": "// Reference values were produced with mne.read_evokeds\nQCOMPARE(n, 55);",
            "test_live": 'QProcess p; p.start("python3", {"-c", "import mne"});',
            "test_run": 'for (auto python : {"python3"})\n    mne::run_process(python, {"-c", "import mne"}, options);',
            "test_helper": "#include <mne/pybridge/python_test_helper.h>\nPythonTestHelper h;",
            "test_inspired": "// Inspired by mne-python test_surface.py\nQVERIFY(ok);",
            "test_record": 'PipelineScript s; s.interpreter = "python3";\n\nQCOMPARE(s.language, x);',
            "test_plain": "QVERIFY(true);",
        })
        self.assertEqual(levels, {
            "test_helper": "cross-validated-live",
            "test_inspired": "tested",
            "test_live": "cross-validated-live",
            "test_plain": "tested",
            "test_record": "tested",
            "test_run": "cross-validated-live",
            "test_static": "cross-validated-static",
        })

    def test_percent_claims(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "README.md").write_text("Covers ~92 % of MNE-Python's core.\nFast.\n", encoding="utf-8")
            claims = audit.percent_claims(root)
        self.assertEqual([(c["line"], c["status"]) for c in claims], [(1, "unsupported")])


class ParityRecordTests(unittest.TestCase):
    def test_record_takes_the_evidence_of_its_registered_test(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            frames = root / "src" / "tests"
            for name, text in {"test_oracle": "// Reference values were produced with mne.read_events",
                               "test_plain": "QVERIFY(true);", "test_orphan": "QVERIFY(true);"}.items():
                (frames / name).mkdir(parents=True)
                (frames / name / f"{name}.cpp").write_text(text, encoding="utf-8")
            (frames / "CMakeLists.txt").write_text("add_subdirectory(test_oracle)\nadd_subdirectory(test_plain)\n",
                                                   encoding="utf-8")
            (root / "doc").mkdir()
            records = [
                {"python": "mne.read_events", "status": "implemented", "mne_cpp": "A", "test": "test_oracle"},
                # The oracle test never names write_events, so it cannot be evidence for it
                {"python": "mne.write_events", "status": "implemented", "mne_cpp": "W", "test": "test_oracle"},
                {"python": "mne.find_events / mne.read_events (stim)", "status": "partial", "mne_cpp": "F",
                 "test": "test_oracle"},
                {"python": "mne.b", "status": "partial", "mne_cpp": "B", "test": "test_plain"},
                {"python": "mne.c", "status": "implemented", "mne_cpp": "C", "test": "test_orphan",
                 "equivalence": "equivalent"},
                {"python": "mne.d", "status": "implemented", "mne_cpp": "D"},
            ]
            (root / "doc" / "api_registry.json").write_text(
                json.dumps({"classes": [], "parity": {"records": records}}), encoding="utf-8")
            report = audit.build_report(root)
        self.assertEqual({c["python"]: c["evidence"] for c in report["claims"]}, {
            "mne.read_events": "cross-validated-static", "mne.write_events": "tested",
            "mne.find_events / mne.read_events (stim)": "cross-validated-static",
            "mne.b": "tested", "mne.c": "unverified", "mne.d": "unverified",
        })
        self.assertEqual(report["summary"]["equivalence_without_static_evidence"], ["C (mne.c)"])
        self.assertEqual(report["summary"]["by_claim"], {"equivalent": 1, "exceeds": 0, "implemented": 3, "partial": 2})

    def test_an_api_may_end_in_a_subscript(self) -> None:
        text = '// The expected values are mne.Info["meas_id"] as MNE-Python reads it\n'
        self.assertTrue(audit.names_api(text, 'mne.Info["meas_id"]'))
        self.assertFalse(audit.names_api(text, 'mne.Info["file_id"]'))
        self.assertFalse(audit.names_api("EpochsSpectrumArray", "mne.time_frequency.EpochsSpectrum"))

    def test_a_method_qualified_api_is_named_with_its_method(self) -> None:
        text = '// spectral_connectivity_epochs for method="coh" and "plv"\n'
        self.assertTrue(audit.names_api(text, "mne_connectivity.spectral_connectivity_epochs"))
        self.assertTrue(audit.names_api(text, "mne_connectivity.spectral_connectivity_epochs (method='coh')"))
        self.assertFalse(audit.names_api(text, "mne_connectivity.spectral_connectivity_epochs (method='gc')"))
        self.assertTrue(audit.names_api(text, "mne.a (x / y) / mne_connectivity.spectral_connectivity_epochs"))

    def test_tolerances_are_the_asserted_thresholds(self) -> None:
        text = ("QVERIFY(diff < 1e-6);\nQVERIFY((a - b).norm() <= 2.5e-10 * scale);\nQVERIFY(m.isApprox(r, 1e-9));\n"
                "const double kTol = 0.01;\nQCOMPARE(x, 3.0);\nconst double expected = -77.6684214541848;\n")
        self.assertEqual(audit.test_tolerances(text), [2.5e-10, 1e-9, 1e-6, 0.01])
        self.assertEqual(audit.tolerance_text(audit.test_tolerances(text)), "2.5e-10 to 0.01")
        self.assertEqual(audit.tolerance_text([]), "exact")


class RepositoryTests(unittest.TestCase):
    def test_every_claim_has_an_evidence_level(self) -> None:
        report = audit.build_report()
        self.assertEqual(sum(report["summary"]["by_evidence"].values()), report["summary"]["claims"])
        lock = json.loads((_SCRIPT_PATH.parents[1] / "parity" / "reference_lock.json").read_text(encoding="utf-8"))
        self.assertEqual(report["reference_environment"]["registry_mne_python_ref"], lock["packages"]["mne"])

    def test_parity_label_is_exactly_the_static_cross_validation(self) -> None:
        """``ctest -L parity`` runs the offline MNE-Python comparisons and nothing else."""
        frames = audit.TESTFRAMES_DIR
        registered = audit.registered_tests(frames)
        static = {name for name, level in audit.test_evidence(frames).items()
                  if level == "cross-validated-static" and name in registered}
        labelled = {d.name for d in frames.iterdir() if (d / "CMakeLists.txt").is_file()
                    and re.search(r"LABELS(?:[ \t]+[a-z-]+)*[ \t]+parity\b", (d / "CMakeLists.txt").read_text(encoding="utf-8"))}
        self.assertEqual(sorted(static - labelled), [])
        self.assertEqual(sorted(labelled - static), [])


if __name__ == "__main__":
    unittest.main()
