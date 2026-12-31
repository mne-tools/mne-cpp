#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    2.4.0
# @date     August, 2026
#
#
# @brief    Tests for the LCOV coverage model and its policy.
"""Tests for ``scripts/quality/summarize_coverage.py`` and the coverage configuration."""

from __future__ import annotations

import importlib.util
import io
import json
import re
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest.mock import patch

_QUALITY_DIR = Path(__file__).resolve().parents[1]
_REPO_ROOT = _QUALITY_DIR.parents[1]
_spec = importlib.util.spec_from_file_location("summarize_coverage", _QUALITY_DIR / "summarize_coverage.py")
assert _spec is not None and _spec.loader is not None
coverage = importlib.util.module_from_spec(_spec)
sys.modules["summarize_coverage"] = coverage
_spec.loader.exec_module(coverage)
sys.path.insert(0, str(_QUALITY_DIR))
import platform_coverage  # noqa: E402


def _record(path: str, lines: dict[int, int], branches: tuple[str, ...] = ()) -> str:
    body = [f"SF:{path}", *(f"BRDA:{entry}" for entry in branches)]
    body += [f"DA:{line},{count}" for line, count in lines.items()]
    return "\n".join(body + ["end_of_record"]) + "\n"


class CoverageTestCase(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.root = Path(self._tmp.name)

    def write(self, name: str, text: str) -> Path:
        path = self.root / name
        path.write_text(text, encoding="utf-8")
        return path

    def parse(self, contents: str):
        return coverage.parse_lcov(self.write("coverage.info", contents))

    def policy(self, exclusions: list) -> Path:
        return self.write("policy.json", json.dumps({"exclusions": exclusions}))


class TestLcovParsing(CoverageTestCase):
    def test_line_and_branch_totals_reconcile(self) -> None:
        files = self.parse(
            _record("/checkout/src/libs/mne/fiff/stream.cpp", {1: 3, 2: 0, 3: 1}, ("2,0,0,1", "2,0,1,0", "3,0,0,-"))
            + _record("/checkout/src/tools/info/mne_show/main.cpp", {1: 0, 2: 5})
        )
        summary = coverage.build_summary(files, commit="abc", source_url=None, top=25)
        totals = summary["totals"]
        self.assertEqual((5, 3, 60.0), (totals["lines_found"], totals["lines_hit"], totals["line_percent"]))
        self.assertEqual((3, 1, 33.33), (totals["branches_found"], totals["branches_hit"], totals["branch_percent"]))
        self.assertEqual({"libs", "tools"}, {name for name, values in summary["scopes"].items() if values["files"]})

    def test_paths_are_repository_relative(self) -> None:
        files = self.parse(
            _record("C:\\work\\src\\apps\\mne_scan\\main.cpp", {1: 0})
            + _record("/home/runner/work/mne-cpp/mne-cpp/build/src/tools/info/x_autogen/moc_a.cpp", {1: 1})
        )
        self.assertEqual(["src/apps/mne_scan/main.cpp", "src/tools/info/x_autogen/moc_a.cpp"],
                         [item.path for item in files])
        self.assertEqual("src/apps/mne_scan", files[0].component)

    def test_sdl_upload_includes_the_browser_bridge_and_zero_hits_but_not_shared_code(self) -> None:
        host = "src/libs/mne/viz/backends/sdl/host/sdl_host.cpp"
        tray = "src/libs/mne/viz/backends/sdl/services/sdl_tray.cpp"
        view = "src/tools/acquisition/mne_acq/acq_view_sdl.cpp"
        browser = "src/libs/mne/viz/backends/sdl/services/sdl_browser_services.cpp"
        shared = "src/libs/mne/viz/brain/brain_scene_view.cpp"
        lcov = self.write("raw.info", _record(host, {2: 1}) + _record(view, {3: 1}) + _record(shared, {4: 1})
                          + _record(browser, {5: 1}) + _record(tray, {6: 0}))
        out = self.root / "sdl.info"
        args = [str(lcov), "--sdl-only", "--repo-root", str(self.root), "--lcov-out", str(out)]
        with patch.object(coverage, "tracked_sources", return_value=[host, tray, view, browser, shared]):
            self.assertEqual(coverage.main(args), 0)
            files = {item.path: item.lines_hit for item in coverage.parse_lcov(out)}
            self.assertEqual(files, {host: 1, tray: 0, view: 1, browser: 1})
            (self.root / tray).parent.mkdir(parents=True)
            (self.root / tray).write_text("void draw() {}", encoding="utf-8")
            lcov.write_text(_record(host, {2: 1}) + _record(view, {3: 0}) + _record(browser, {5: 1}), encoding="utf-8")
            with redirect_stderr(io.StringIO()) as errors:
                self.assertEqual(coverage.main(args), 1)
            self.assertIn(f"missing from the report: {tray}", errors.getvalue())
            self.assertIn(f"no executed SDL lines in {view}", errors.getvalue())

    def test_duplicate_records_are_summed(self) -> None:
        files = self.parse(
            _record("/a/src/libs/mne/fwd/example.cpp", {1: 0, 2: 1}, ("1,0,0,-",))
            + _record("/b/src/libs/mne/fwd/example.cpp", {1: 2, 2: 0}, ("1,0,0,4",))
        )
        self.assertEqual(1, len(files))
        self.assertEqual({1: 2, 2: 1}, files[0].lines)
        self.assertEqual(1, files[0].branches_hit)

    def test_unterminated_record_fails(self) -> None:
        with self.assertRaisesRegex(ValueError, "unterminated LCOV record"):
            self.parse("SF:/checkout/src/libs/mne/fiff/stream.cpp\nDA:1,1\n")

    def test_out_of_scope_record_fails(self) -> None:
        with self.assertRaisesRegex(ValueError, "outside the measured production scope"):
            self.parse(_record("/checkout/src/tests/test_fiff/test.cpp", {1: 1}))

    def test_written_report_round_trips(self) -> None:
        files = self.parse(_record("/x/src/libs/mne/fwd/a.cpp", {3: 1, 1: 0}, ("3,0,1,0", "3,0,0,2", "4,1,0,-")))
        out = self.root / "out.info"
        coverage.write_lcov(files, out)
        text = out.read_text(encoding="utf-8")
        self.assertIn("SF:src/libs/mne/fwd/a.cpp\n", text)
        self.assertIn("BRDA:4,1,0,-\n", text)
        self.assertNotIn("FN:", text)
        again = coverage.parse_lcov(out)
        self.assertEqual((files[0].lines, files[0].branches), (again[0].lines, again[0].branches))


class TestExclusions(CoverageTestCase):
    def test_missing_reason_is_rejected(self) -> None:
        """An exclusion without a reason is a policy error."""
        for entry in ({"pattern": "src/tools/*"}, {"pattern": "src/tools/*", "reason": "  "},
                      {"pattern": "", "reason": "x"}, {"pattern": "a", "reason": "b", "owner": "c"}):
            with self.subTest(entry=entry):
                with self.assertRaises(coverage.PolicyError):
                    coverage.load_exclusions(self.policy([entry]))

    def test_main_rejects_policy_without_reason(self) -> None:
        lcov = self.write("c.info", _record("/x/src/libs/mne/fwd/a.cpp", {1: 1}))
        err = io.StringIO()
        with redirect_stdout(io.StringIO()), redirect_stderr(err):
            code = coverage.main([str(lcov), "--policy", str(self.policy([{"pattern": "*"}]))])
        self.assertEqual(1, code)
        self.assertIn("missing reason", err.getvalue())

    def test_excluded_files_leave_totals_and_are_listed(self) -> None:
        lcov = self.write("c.info", _record("/b/src/tools/t/x_autogen/moc_a.cpp", {1: 0, 2: 0})
                          + _record("/b/src/tools/t/main.cpp", {1: 1}))
        policy = self.policy([{"pattern": "*_autogen/*", "reason": "generated"}])
        out, summary = self.root / "f.info", self.root / "s.json"
        with redirect_stdout(io.StringIO()):
            code = coverage.main([str(lcov), "--policy", str(policy), "--lcov-out", str(out), "--json", str(summary)])
        self.assertEqual(0, code)
        self.assertNotIn("autogen", out.read_text(encoding="utf-8"))
        data = json.loads(summary.read_text(encoding="utf-8"))
        self.assertEqual((1, 1), (data["totals"]["lines_found"], data["totals"]["lines_hit"]))
        self.assertEqual([{"pattern": "*_autogen/*", "reason": "generated", "reported_files": 1,
                           "reported_lines": 2, "tracked_files": 0}], data["exclusions"])

    def test_stale_exclusion_is_reported(self) -> None:
        entries = [{"pattern": "src/tools/gone/*", "reason": "x"}, {"pattern": "src/tools/t/*", "reason": "y"}]
        self.assertEqual(["src/tools/gone/*"], coverage.stale_exclusions(entries, {"src/tools/t/a.cpp"}))


class TestCompleteness(unittest.TestCase):
    SOURCES = {
        "src/libs/mne/a/reported.cpp": "int f() { return 1; }\n",
        "src/libs/mne/a/unbuilt.cpp": "int g() { return 2; }\n",
        "src/libs/mne/a/empty.cpp": "/* header */\n#include \"empty.h\"\n\nusing namespace A;\n// done\n",
        "src/libs/mne/a/header.h": "int f();\n",
        "src/tools/t/template/plugin.cpp": "void h() {}\n",
    }

    def check(self, reported: set[str], exclusions: list | None = None) -> dict:
        return coverage.check_completeness(reported, sorted(self.SOURCES), exclusions or [], self.SOURCES.__getitem__)

    def test_every_translation_unit_is_accounted_for(self) -> None:
        """A compiled-nowhere unit with code is reported as missing."""
        result = self.check({"src/libs/mne/a/reported.cpp"},
                            [{"pattern": "src/tools/t/template/*", "reason": "template"}])
        self.assertEqual(["src/libs/mne/a/unbuilt.cpp"], result["missing"])
        self.assertEqual(["src/libs/mne/a/empty.cpp"], result["no_executable_code"])
        self.assertEqual((4, 1, 1), (result["translation_units"], result["reported"], result["excluded"]))

    def test_untracked_report_entries_are_flagged(self) -> None:
        result = self.check({"src/libs/mne/a/reported.cpp", "src/libs/mne/a/generated.cpp"})
        self.assertEqual(["src/libs/mne/a/generated.cpp"], result["untracked"])


class TestPlatformCoverage(CoverageTestCase):
    def test_windows_cobertura_keeps_zero_lines_and_folds_overlapping_class_ranges(self) -> None:
        def binding(path: str, hits: int) -> str:
            filename = "D:\\a\\mne-cpp\\" + path.replace("/", "\\")
            return (f'<class filename="{filename}"><lines><line number="3" hits="{hits}"/>'
                    '<line number="6" hits="0"/></lines></class>')

        amp, tmsi = sorted(platform_coverage.WINDOWS)
        report = self.write("native.xml", "<coverage>" + binding(amp, 2) + binding(amp, 0) + binding(tmsi, 1)
                            + binding("src/libs/mne/other.cpp", 2) + "</coverage>")
        out = self.root / "windows.info"
        platform_coverage.export("windows", report, out)
        records = {item.path: item.lines for item in coverage.parse_lcov(out)}
        self.assertEqual(records, {amp: {3: 2, 6: 0}, tmsi: {3: 1, 6: 0}})
        report.write_text("<coverage>" + binding(amp, 1) + binding(tmsi, 0) + "</coverage>", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "no executed lines"):
            platform_coverage.export("windows", report, out)

    def test_macos_requires_appkit_and_excludes_unrelated_sources(self) -> None:
        appkit = "src/libs/mne/viz/backends/sdl/services/sdl_mac_menus_appkit.mm"
        native = "".join(_record(path, {3: 1}) for path in sorted(platform_coverage.MACOS - {appkit}))
        report = self.write("metal.info", native + _record("src/libs/mne/viz/other.cpp", {4: 1}))
        out = self.root / "macos.info"
        with self.assertRaisesRegex(ValueError, "sdl_mac_menus_appkit"):
            platform_coverage.export("macos", report, out)
        report.write_text(report.read_text(encoding="utf-8") + _record(appkit, {3: 1, 4: 0}), encoding="utf-8")
        platform_coverage.export("macos", report, out)
        self.assertEqual({item.path for item in coverage.parse_lcov(out)}, platform_coverage.MACOS)


class TestCodecovModel(CoverageTestCase):
    def test_branch_counters_decide_the_line_and_partials_are_hits(self) -> None:
        files = self.parse(_record("/x/src/libs/mne/a/b.cpp", {1: 1, 2: 1, 3: 0, 4: 5},
                                   ("2,0,0,1", "2,0,1,0", "4,0,0,0", "4,0,1,-")))
        self.assertEqual((4, 2), coverage.codecov_counts(files[0]))

    def test_reconcile_names_every_difference(self) -> None:
        files = self.parse(_record("/x/src/libs/mne/a/b.cpp", {1: 1, 2: 0})
                           + _record("/x/src/libs/mne/a/c.cpp", {1: 1}))
        codecov = {"files": [{"name": "src/libs/mne/a/b.cpp", "totals": {"lines": 2, "hits": 1}},
                             {"name": "src/libs/mne/a/d.cpp", "totals": {"lines": 1, "hits": 0}}]}
        self.assertEqual(["src/libs/mne/a/c.cpp: missing from Codecov",
                          "src/libs/mne/a/d.cpp: in Codecov but not in the report"],
                         coverage.reconcile(files, codecov))
        codecov["files"][0]["totals"]["hits"] = 2
        self.assertIn("src/libs/mne/a/b.cpp: Codecov 2/2, expected 1/2", coverage.reconcile(files, codecov))


class TestSummary(CoverageTestCase):
    def test_priority_order_is_deterministic(self) -> None:
        files = self.parse(_record("/c/src/libs/mne/fwd/z.cpp", {1: 1, 2: 0})
                           + _record("/c/src/libs/mne/fwd/a.cpp", {1: 1, 2: 0})
                           + _record("/c/src/libs/mne/fwd/b.cpp", {1: 0, 2: 0, 3: 0}))
        summary = coverage.build_summary(files, commit=None, source_url=None, top=2)
        self.assertEqual(["src/libs/mne/fwd/b.cpp", "src/libs/mne/fwd/a.cpp"],
                         [item["path"] for item in summary["priority_files"]])


class TestRepositoryConfiguration(unittest.TestCase):
    """The committed policy, codecov.yml and workflow describe one coverage model."""

    def test_committed_exclusions_have_reasons(self) -> None:
        entries = coverage.load_exclusions(coverage.POLICY_FILE)
        self.assertTrue(entries)
        self.assertEqual(len(entries), len({entry["pattern"] for entry in entries}))
        # CI fails on an exclusion that matches no tracked source; catch it before pushing
        source_entries = [entry for entry in entries if entry["pattern"].startswith("src/")]
        self.assertEqual([], coverage.stale_exclusions(source_entries, set(coverage.tracked_sources(_REPO_ROOT))))

    def test_every_module_has_a_codecov_component(self) -> None:
        text = (_REPO_ROOT / ".github" / "codecov.yml").read_text(encoding="utf-8")
        declared = dict(re.findall(r"component_id: (\S+)\s+name: \S+\s+paths:\s+- (\S+)", text))
        expected = {scope: f"src/{scope}/**" for scope in coverage.SCOPES}
        for scope in coverage.SCOPES:
            parent = "libs/mne" if scope == "libs" else scope  # the libraries live under src/libs/mne/
            for module in sorted(p for p in (_REPO_ROOT / "src" / parent).iterdir() if p.is_dir()):
                expected[f"{scope}_{module.name}"] = f"src/{parent}/{module.name}/**"
        for backend in ("qt", "sdl"):
            expected[f"libs_viz_{backend}"] = f"src/libs/mne/viz/backends/{backend}/**"
        self.assertEqual(expected, declared)

    def test_codecov_counts_lines_like_the_gate(self) -> None:
        text = (_REPO_ROOT / ".github" / "codecov.yml").read_text(encoding="utf-8")
        self.assertRegex(text, r"lcov:\s+partials_as_hits: true")
        self.assertRegex(text, r"project:\s+default:\s+target: auto\s+threshold: 0\.1%")
        self.assertRegex(text, r"patch:\s+default:\s+target: 90%")

    def test_workflow_uses_the_model(self) -> None:
        text = (_REPO_ROOT / ".github" / "workflows" / "_reusable-tests.yml").read_text(encoding="utf-8")
        self.assertIn("fastcov --gcov gcov-16 --process-gcno --branch-coverage", text)
        self.assertRegex(text, r"summarize_coverage\.py coverage_raw\.info\s+\\\s+--repo-root \. --lcov-out coverage_filtered\.info")
        self.assertIn("check_coverage_gate.py coverage_filtered.info", text)

    def test_publish_only_complete_coverage(self) -> None:
        """Cancellation must never leave the platform supplement as the project total."""
        workflows = _REPO_ROOT / ".github" / "workflows"
        qt = (workflows / "_reusable-tests.yml").read_text(encoding="utf-8")
        sdl = (workflows / "_reusable-ui-sdl.yml").read_text(encoding="utf-8")
        ci = (workflows / "_reusable-ci.yml").read_text(encoding="utf-8")
        self.assertNotIn("codecov/codecov-action", qt + sdl)
        self.assertEqual(ci.count("codecov/codecov-action"), 1)
        job = ci.split("  Coverage:", 1)[1].split("\n  # ──", 1)[0]
        self.assertIn("needs: [UIQt, UISDL]", job)
        self.assertIn("!cancelled() && inputs.coverage", job)
        before, upload = job.split("uses: codecov/codecov-action")
        for artifact in ("coverage-report", "sdl-coverage-report", "platform-coverage-macos", "platform-coverage-windows"):
            self.assertIn("name: " + artifact + "\n", before)
        reports = ["coverage_" + name + ".info" for name in ("filtered", "sdl", "macos", "windows")]
        self.assertIn("for report in " + " ".join(reports), before)
        self.assertIn("files: " + ",".join(reports), upload)
        for setting in ("disable_file_fixes", "disable_search", "fail_ci_if_error"):
            self.assertIn(setting + ": true", upload)

    def test_tests_compiling_measured_sources_are_instrumented(self) -> None:
        # An uninstrumented copy of a measured source makes its tests count as 0 % covered.
        measured = [_REPO_ROOT / "src" / scope for scope in coverage.SCOPES]
        uninstrumented = []
        for cmake in sorted((_REPO_ROOT / "src" / "tests").glob("*/CMakeLists.txt")):
            text = cmake.read_text(encoding="utf-8")
            variables = {"CMAKE_SOURCE_DIR": str(_REPO_ROOT)}
            variables.update(re.findall(r"set\((\w+)\s+([^\s)]+)\)", text))
            for source in re.findall(r"[^\s()\"]+\.cpp", text):
                resolved = source
                for _ in range(3):
                    resolved = re.sub(r"\$\{(\w+)\}", lambda m: variables.get(m.group(1), m.group(0)), resolved)
                path = (cmake.parent / resolved).resolve()
                if any(path.is_relative_to(root) for root in measured) and "WITH_CODE_COV" not in text:
                    uninstrumented.append(cmake.parent.name)
                    break
        self.assertEqual([], uninstrumented)


if __name__ == "__main__":
    unittest.main()
