# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Tests for scripts/bench/run_benchmarks.py.

@since 3.0.0
"""

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path

_SCRIPT = Path(__file__).resolve().parents[2] / "bench" / "run_benchmarks.py"
_spec = importlib.util.spec_from_file_location("run_benchmarks", _SCRIPT)
bench = importlib.util.module_from_spec(_spec)
sys.modules["run_benchmarks"] = bench
_spec.loader.exec_module(bench)


def metrics(*names: str, value: float = 1.0) -> dict:
    return {name: {"name": name, "value": value} for name in names}


FULL = metrics(*[f"ring_int16_{n}_ch" for n in (1, 64, 1024, 4096)],
               *[f"wake_{r}_{p}" for r in ("spin", "output", "block") for p in ("p50", "p99", "p999")],
               "paced_float32_64_ch_1_khz", "paced_float32_1000_ch_20_khz", "record_float32_256_ch_20_khz")


class TestAcqCharts(unittest.TestCase):
    def test_every_metric_is_charted(self):
        charts = {c["id"]: c for c in bench.acq_charts(FULL)}
        self.assertEqual([p["x"] for p in charts["acq_throughput"]["series"][0]["points"]],
                         ["1 channel", "64 channels", "1024 channels", "4096 channels"])
        self.assertEqual(len(charts["acq_paced"]["series"][0]["points"]), 3)
        self.assertNotIn("notes", charts["acq_paced"])

    def test_a_build_without_fiff_recording_charts_the_rest(self):
        # scripts/ci/acq_bench builds the tool without the FIFF bridge, so it measures no recording
        partial = {k: v for k, v in FULL.items() if not k.startswith("record_")}
        paced = {c["id"]: c for c in bench.acq_charts(partial)}["acq_paced"]
        self.assertEqual([p["x"] for p in paced["series"][0]["points"]], ["64 ch × 1 kHz", "1000 ch × 20 kHz"])

    def test_a_loss_becomes_a_note(self):
        lossy = {**FULL, **metrics("paced_int16_4_ch_62500_khz", value=-1.0)}
        paced = {c["id"]: c for c in bench.acq_charts(lossy)}["acq_paced"]
        self.assertEqual(paced["notes"], ["Lost samples on this machine: 4 ch × 62.5 MHz int16."])


def viz_row(scene: str, backend: str, median: float, p95: float) -> dict:
    return {"scene": scene, "kind": "3d" if scene in ("brain_estimate", "mri_slices", "multimodal") else "2d",
            "renderer": "qrhi metal" if backend == "qt" else "sdl metal/msl", "backend": backend, "frames": 300,
            "median_ms": median, "p95_ms": p95, "cpu_ms_per_frame": median / 2, "gpu_ms": None, "png": None}


class TestVizCharts(unittest.TestCase):
    """The Qt vs SDL3 benchmark (D65): charts and the switch criterion."""

    def measured(self, sdl_slower_in: str | None = None) -> dict:
        rows = []
        for scene in bench.VIZ_SCENES:
            rows.append(viz_row(scene, "qt", 4.0, 6.0))
            rows.append(viz_row(scene, "sdl", 5.0 if scene == sdl_slower_in else 3.0, 6.5 if scene == sdl_slower_in else 6.0))
        return {"frames": 300, "warmup": 30, "width": 1280, "height": 800, "ratio": 2.0, "results": rows}

    def test_frame_and_cpu_charts_per_scene_and_backend(self):
        frame, cpu = bench.viz_charts(self.measured())
        self.assertEqual(frame["id"], "viz_qt_vs_sdl3")
        self.assertEqual([s["label"] for s in frame["series"]], ["Qt (QRhi)", "SDL3 (SDL GPU)"])
        self.assertEqual([p["x"] for p in frame["series"][0]["points"]], list(bench.VIZ_SCENES.values()))
        self.assertEqual(frame["series"][0]["points"][0], {"x": "2-D plot widgets", "y": 4.0, "high": 6.0})
        self.assertEqual(cpu["series"][1]["points"][0], {"x": "2-D plot widgets", "y": 1.5})
        self.assertIn("1280 x 800 at 2x", frame["subtitle"])

    def test_the_switch_criterion_needs_median_and_p95_in_every_scene(self):
        self.assertTrue(bench.switch_criterion(self.measured()["results"])["met"])
        slower = bench.switch_criterion(self.measured("multimodal")["results"])
        self.assertFalse(slower["met"])
        self.assertEqual(slower["sdl_slower"], ["multimodal"])
        self.assertIn("SDL3 is slower in 3-D multimodal scene", slower["summary"])
        # A p95 above Qt's alone fails it as well
        rows = self.measured()["results"]
        rows[-1] = viz_row("multimodal", "sdl", 3.0, 6.01)
        self.assertEqual(bench.switch_criterion(rows)["sdl_slower"], ["multimodal"])

    def test_a_scene_measured_with_one_backend_only_fails_the_criterion(self):
        rows = [r for r in self.measured()["results"] if not (r["scene"] == "trace_view" and r["backend"] == "qt")]
        criterion = bench.switch_criterion(rows)
        self.assertFalse(criterion["met"])
        self.assertEqual(criterion["missing"], ["trace_view"])


class TestMerge(unittest.TestCase):
    def test_kept_charts_keep_their_commit_and_date(self):
        previous = {"environment": {"commit": "old", "date": "2026-11-23"},
                    "charts": [{"id": "acq", "series": []}, {"id": "inverse", "series": [1]},
                               {"id": "forward", "series": [], "environment": {"commit": "older", "date": "2026-11-01"}}]}
        current = {"environment": {"commit": "new", "date": "2026-11-25"},
                   "charts": [{"id": "inverse", "series": [2]}, {"id": "startup", "series": []}]}
        merged = bench.merge(previous, current)
        self.assertEqual(merged["environment"]["commit"], "new")
        self.assertEqual([c["id"] for c in merged["charts"]], ["acq", "inverse", "forward", "startup"])
        self.assertEqual(merged["charts"][0]["environment"], {"commit": "old", "date": "2026-11-23"})
        self.assertEqual(merged["charts"][1], {"id": "inverse", "series": [2]})
        self.assertEqual(merged["charts"][2]["environment"]["commit"], "older")


class TestBinary(unittest.TestCase):
    def test_the_given_build_directory_comes_first(self):
        with tempfile.TemporaryDirectory() as tmp:
            tool = Path(tmp) / "mne_acq_bench"
            tool.write_text("")
            self.assertEqual(bench.binary(Path(tmp), "mne_acq_bench"), tool)


if __name__ == "__main__":
    unittest.main()
