# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Tests for scripts/bench/render_charts.py.

@since 3.0.0
"""

import importlib.util
import sys
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

_SCRIPT = Path(__file__).resolve().parents[2] / "bench" / "render_charts.py"
_spec = importlib.util.spec_from_file_location("render_charts", _SCRIPT)
charts = importlib.util.module_from_spec(_spec)
sys.modules["render_charts"] = charts
_spec.loader.exec_module(charts)

RESULTS = {
    "environment": {"machine": "CPU, 8 cores, 16 GB", "os": "Linux", "compiler": "GCC 14 Release",
                    "commit": "abc1234567", "date": "2026-11-22", "reference": "MNE-Python 1.11"},
    "charts": [{"id": "forward", "title": "Forward <solution>", "unit": "s", "higher_is_better": False,
                "command": "run_benchmarks.py --suites forward",
                "series": [{"label": "MNE-CPP", "points": [{"x": "oct-6", "y": 2.0}]},
                           {"label": "MNE-Python", "points": [{"x": "oct-6", "y": 8.0}]}]}],
}


class TestRenderCharts(unittest.TestCase):
    def test_nice_ceiling(self):
        self.assertEqual([charts.nice_ceiling(v) for v in (0.7, 3, 7, 12, 20.6, 99)], [1, 5, 10, 20, 25, 100])

    def test_reference_is_named_only_on_charts_that_compare_with_it(self):
        own = {"id": "acq", "title": "Ring", "unit": "GB/s", "higher_is_better": True, "command": "mne_acq_bench",
               "series": [{"label": "MNE-CPP", "points": [{"x": "64 channels", "y": 17.7}]}]}
        svgs = charts.render({**RESULTS, "charts": [own, RESULTS["charts"][0]]})
        self.assertNotIn("MNE-Python 1.11", svgs["acq.svg"])
        self.assertIn("Reference: MNE-Python 1.11", svgs["forward.svg"])

    def test_chart_is_valid_svg_with_provenance(self):
        svg = charts.render(RESULTS)["forward.svg"]
        root = ET.fromstring(svg)
        texts = " ".join(t.text or "" for t in root.iter("{http://www.w3.org/2000/svg}text"))
        self.assertIn("Forward <solution>", texts)
        for fact in ("CPU, 8 cores", "GCC 14 Release", "abc1234567", "MNE-Python 1.11", "run_benchmarks.py --suites forward",
                     "lower is better"):
            self.assertIn(fact, texts)
        bars = [r for r in root.iter("{http://www.w3.org/2000/svg}rect") if r.find("{http://www.w3.org/2000/svg}title") is not None]
        widths = [float(r.get("width")) for r in bars]
        self.assertAlmostEqual(widths[1] / widths[0], 4.0, places=3)

    def test_a_high_value_is_a_line_beyond_the_bar_and_in_the_table(self):
        chart = {"id": "viz", "title": "Qt vs SDL3", "unit": "ms", "higher_is_better": False, "command": "run_benchmarks.py --suites viz",
                 "series": [{"label": "Qt (QRhi)", "points": [{"x": "3-D", "y": 2.0, "high": 8.0}]},
                            {"label": "SDL3 (SDL GPU)", "points": [{"x": "3-D", "y": 1.0, "high": 4.0}]}]}
        results = {**RESULTS, "charts": [chart]}
        root = ET.fromstring(charts.render(results)["viz.svg"])
        texts = " ".join(t.text or "" for t in root.iter("{http://www.w3.org/2000/svg}text"))
        self.assertIn("2.00 (8.00)", texts)
        # The axis reaches the highest p95; the line of the Qt bar ends at 8 of 10
        bars = [r for r in root.iter("{http://www.w3.org/2000/svg}rect") if r.find("{http://www.w3.org/2000/svg}title") is not None]
        lines = [line for line in root.iter("{http://www.w3.org/2000/svg}line") if line.get("stroke") == "#333"]
        start = float(bars[0].get("x"))
        self.assertAlmostEqual((float(lines[0].get("x2")) - start) / (float(bars[0].get("width")) / 0.2), 0.8, places=3)
        self.assertIn("| 3-D | 2.00 ms (p95 8.00) | 1.00 ms (p95 4.00) |", charts.render_page(results, "# Performance"))

    def test_a_loss_is_shown_on_the_chart_and_the_page(self):
        results = {**RESULTS, "charts": [{**RESULTS["charts"][0], "notes": ["Lost samples on this machine: 4 ch."]}]}
        svg = charts.render(results)["forward.svg"]
        self.assertIn("Lost samples on this machine: 4 ch.", svg)
        ET.fromstring(svg)
        page = charts.render_page(results, "# Performance")
        self.assertIn(":::caution\nLost samples on this machine: 4 ch.\n:::", page)

    def test_page_tables_every_number_and_names_the_test_system(self):
        page = charts.render_page(RESULTS, "# Performance")
        self.assertIn("| oct-6 | 2.00 s | 8.00 s |", page)
        # MDX reads < and { as JSX
        self.assertIn("## Forward &lt;solution&gt;", page)
        self.assertIn("| MNE-CPP commit | `abc1234567` |", page)
        self.assertIn("Reproduce: `run_benchmarks.py --suites forward`", page)

    def test_a_chart_from_an_earlier_run_names_its_commit(self):
        earlier = {**RESULTS["charts"][0], "environment": {"commit": "old1234567", "date": "2026-11-01"}}
        results = {**RESULTS, "charts": [earlier]}
        self.assertIn("commit old1234567 · 2026-11-01", charts.render(results)["forward.svg"])
        page = charts.render_page(results, "# Performance")
        self.assertIn("| Earlier run | 2026-11-01, commit `old1234567` (the charts that say so) |", page)
        self.assertIn("Measured 2026-11-01 at commit `old1234567`.", page)

    def test_rendering_is_deterministic(self):
        self.assertEqual(charts.render(RESULTS), charts.render(RESULTS))


if __name__ == "__main__":
    unittest.main()
