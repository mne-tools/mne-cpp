#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Tests for the parity matrix (T24.1): the joiner, the drift detection and the ratchet.
"""Tests for ``scripts/parity/parity_matrix.py`` and ``scripts/parity/parity_inventory.py`` on fake inventories."""

from __future__ import annotations

import sys
import types
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "parity"))

import parity_inventory  # noqa: E402
import parity_matrix as pm  # noqa: E402

AREAS = [{"id": "io", "label": "Data I/O"}, {"id": "epochs", "label": "Epochs"}]


def api(python: str, namespace: str = "mne", kind: str = "function") -> dict:
    return {"python": python, "package": "mne", "namespace": namespace, "kind": kind, "deprecated": False}


def context(**overrides) -> pm.Context:
    ctx = pm.Context(
        commands={"mne_browse": {"browse.open", "browse.average"}},
        tools={"mne_process_raw"},
        classes={"Raw": "class Raw { bool read_raw_segment(); };", "Epochs": "class Epochs { void average(); };"},
        headers="Raw read_raw_fif(const std::filesystem::path& path);",
        tests={"test_raw_python": "cross-validated-static", "test_raw": "tested", "test_gen": "tested"},
        test_texts={"test_raw_python": "values of mne.io.read_raw_fif and raw.get_data",
                    "test_raw": "read_raw_fif", "test_gen": "plot_topomap of MNE-Python"},
        fixtures={"test_gen": {"generators": ["src/tests/test_gen/data/make.py"], "fixtures": {}}},
        scenarios={"mne-browse/average": {"application": "mne_browse", "commands": ["browse.average"],
                                          "file": "src/tests/workflows/mne-browse/average.scenario.json"}},
    )
    for key, value in overrides.items():
        setattr(ctx, key, value)
    return ctx


def data(entries=(), rules=(), namespace_areas=None) -> dict:
    return {"packages": {}, "areas": AREAS, "namespace_areas": namespace_areas or {"mne.io": "io", "mne": "epochs"},
            "rules": list(rules), "entries": list(entries)}


def resolve(inventory, entries=(), rules=(), ctx=None):
    rows, problems = pm.resolve(inventory, data(entries, rules), ctx or context())
    return {row["python"]: row for row in rows}, problems


class JoinTests(unittest.TestCase):
    def test_status_follows_mapping_and_oracle(self) -> None:
        inventory = [api("mne.io.read_raw_fif", "mne.io"), api("mne.io.read_raw_edf", "mne.io"),
                     api("mne.io.read_raw_cnt", "mne.io"), api("mne.io.get_data", "mne.io"),
                     api("mne.datasets_x", "mne")]
        rows, problems = resolve(inventory, entries=[
            {"python": "mne.io.read_raw_fif", "api": ["read_raw_fif()"], "oracles": ["test_raw_python"]},
            {"python": "mne.io.read_raw_edf", "commands": ["mne_browse:browse.open"]},
            {"python": "mne.io.read_raw_cnt", "note": "CNT is not read"},
            {"python": "mne.io.get_data", "api": ["Raw::read_raw_segment"], "oracles": ["test_raw_python"],
             "differences": "reads a span"},
        ], rules=[{"match": "mne.datasets_*", "out_of_scope": "downloads example data"}])
        self.assertEqual(problems, [])
        self.assertEqual({p: r["status"] for p, r in rows.items()}, {
            "mne.io.read_raw_fif": "parity", "mne.io.read_raw_edf": "partial", "mne.io.read_raw_cnt": "missing",
            "mne.io.get_data": "partial", "mne.datasets_x": "out-of-scope"})
        self.assertEqual(rows["mne.io.read_raw_fif"]["area"], "io")
        self.assertEqual(rows["mne.datasets_x"]["area"], "epochs")
        self.assertEqual(rows["mne.datasets_x"]["reason"], "downloads example data")

    def test_registry_class_is_joined(self) -> None:
        ctx = context(class_python={"mne.Epochs": ["Epochs"]})
        rows, problems = resolve([api("mne.Epochs", kind="class")], entries=[{"python": "mne.Epochs"}], ctx=ctx)
        self.assertEqual(problems, [])
        self.assertEqual(rows["mne.Epochs"]["api"], ["Epochs"])
        self.assertEqual(rows["mne.Epochs"]["status"], "partial")

    def test_entry_overrides_a_rule_and_later_rules_win(self) -> None:
        inventory = [api("mne.viz.plot_raw", "mne.viz"), api("mne.viz.plot_cov", "mne.viz")]
        rows, problems = resolve(inventory, rules=[
            {"match": "mne.viz.*", "area": "io", "missing": "no figure"},
            {"match": "mne.viz.plot_cov", "area": "epochs"},
        ], entries=[{"python": "mne.viz.plot_raw", "commands": ["mne_browse:browse.open"], "view": "the traces"}])
        self.assertEqual(problems, [])
        self.assertEqual(rows["mne.viz.plot_raw"]["status"], "partial")
        self.assertEqual(rows["mne.viz.plot_raw"]["view"], "the traces")
        self.assertEqual(rows["mne.viz.plot_cov"]["status"], "missing")
        self.assertEqual(rows["mne.viz.plot_cov"]["note"], "no figure")
        self.assertEqual(rows["mne.viz.plot_cov"]["area"], "epochs")

    def test_generator_test_and_scenario_are_oracles(self) -> None:
        inventory = [api("mne.viz.plot_topomap", "mne.io"), api("mne.Epochs.average", "mne.Epochs", "method")]
        rows, problems = resolve(inventory, entries=[
            {"python": "mne.viz.plot_topomap", "api": ["Raw"], "oracles": ["test_gen"]},
            {"python": "mne.Epochs.average", "commands": ["mne_browse:browse.average"],
             "oracles": ["scenario:mne-browse/average"]},
        ])
        self.assertEqual(problems, [])
        self.assertEqual(rows["mne.viz.plot_topomap"]["status"], "parity")
        self.assertEqual(rows["mne.viz.plot_topomap"]["oracles"][0]["generators"],
                         ["src/tests/test_gen/data/make.py"])
        self.assertEqual(rows["mne.Epochs.average"]["status"], "parity")


class DriftTests(unittest.TestCase):
    def assertProblem(self, problems: list[str], text: str) -> None:
        self.assertTrue(any(text in problem for problem in problems), f"no '{text}' in {problems}")

    def test_unclassified_and_stale_names(self) -> None:
        _, problems = resolve([api("mne.new_function")], entries=[{"python": "mne.removed_function"}],
                              rules=[{"match": "mne.gone.*", "out_of_scope": "gone"}])
        self.assertProblem(problems, "mne.new_function: classified nowhere")
        self.assertProblem(problems, "mne.removed_function: an entry names an API the pinned inventory does not have")
        self.assertProblem(problems, "rule mne.gone.*: matches no API")

    def test_an_area_rule_alone_does_not_classify(self) -> None:
        _, problems = resolve([api("mne.viz.plot_x", "mne.viz")], rules=[{"match": "mne.viz.*", "area": "io"}])
        self.assertProblem(problems, "mne.viz.plot_x: classified nowhere")

    def test_mappings_must_exist(self) -> None:
        _, problems = resolve([api("mne.a"), api("mne.b"), api("mne.c"), api("mne.d"), api("mne.e")], entries=[
            {"python": "mne.a", "commands": ["mne_browse:browse.gone", "cli:mne_gone", "mne_nowhere:x.y"]},
            {"python": "mne.b", "api": ["Gone", "Raw::gone", "gone()"]},
            {"python": "mne.c", "api": ["Raw"], "oracles": ["test_unregistered", "test_raw"]},
            {"python": "mne.d", "api": ["Raw"], "oracles": ["test_raw_python"]},
            {"python": "mne.e", "commands": ["mne_browse:browse.open"], "oracles": ["scenario:mne-browse/average",
                                                                                     "scenario:mne-browse/gone"]},
        ])
        for text in ("'browse.gone' is no command of mne_browse", "'mne_gone' is no tool under src/tools",
                     "'mne_nowhere' has no command registry", "'Gone' is no class", "has no member 'gone'",
                     "no library header declares gone()", "'test_unregistered' is no registered test",
                     "'test_raw' does not compare with MNE-Python", "'test_raw_python' does not name d",
                     "runs none of the commands of mne.e", "'scenario:mne-browse/gone' is no workflow scenario"):
            self.assertProblem(problems, text)

    def test_invalid_oracle_does_not_count(self) -> None:
        rows, _ = resolve([api("mne.read_raw_fif")], entries=[
            {"python": "mne.read_raw_fif", "api": ["Raw"], "oracles": ["test_raw"]}])
        self.assertEqual(rows["mne.read_raw_fif"]["status"], "partial")

    def test_out_of_scope_must_not_be_mapped(self) -> None:
        ctx = context(class_python={"mne.Report": ["Raw"]})
        _, problems = resolve([api("mne.Report", kind="class")],
                              entries=[{"python": "mne.Report", "out_of_scope": "HTML reports"}], ctx=ctx)
        self.assertProblem(problems, "mne.Report: out of scope, but MNE-CPP maps it to Raw")

    def test_registry_claim_contradicts_missing(self) -> None:
        ctx = context(registry_status={"mne.concatenate_raws": "implemented"})
        _, problems = resolve([api("mne.concatenate_raws")], entries=[{"python": "mne.concatenate_raws"}], ctx=ctx)
        self.assertProblem(problems, "doc/api_registry.json calls it implemented, the matrix missing")

    def test_registry_python_names(self) -> None:
        self.assertEqual(pm.registry_python_names("mne.beamformer.make_lcmv / apply_lcmv"),
                         ["mne.beamformer.make_lcmv", "mne.beamformer.apply_lcmv"])
        self.assertEqual(pm.registry_python_names("mne.filter.filter_data (method='iir')"), ["mne.filter.filter_data"])
        self.assertEqual(pm.registry_python_names("mne.stats.bonferroni_correction, mne.stats.fdr_correction"),
                         ["mne.stats.bonferroni_correction", "mne.stats.fdr_correction"])
        self.assertEqual(pm.registry_python_names(None), [])

    def test_live_commands(self) -> None:
        entries = {"entries": [{"python": "mne.a", "commands": ["mne_browse:browse.open", "mne_scan:scan.start"]},
                               {"python": "mne.b", "commands": ["mne_browse:browse.gone", "cli:mne_process_raw"]}],
                   "rules": []}
        errors, notes = pm.check_live_commands(entries, {"mne_browse": {"browse.open": "Open", "browse.new": "New"}},
                                               {"mne_browse": {"browse.open", "browse.gone"}})
        self.assertEqual(errors, ["the parity matrix maps to mne_browse:browse.gone, which mne_browse "
                                  "--registry-json does not list"])
        self.assertEqual(len(notes), 1)
        self.assertIn("1 new and 1 removed", notes[0])


class RatchetTests(unittest.TestCase):
    def summary(self) -> dict:
        rows = ([{"area": "io", "status": "parity", "package": "mne"}] * 1
                + [{"area": "io", "status": "missing", "package": "mne"}] * 3
                + [{"area": "epochs", "status": "out-of-scope", "package": "mne"}])
        return pm.summarise(rows, AREAS)

    def test_share_excludes_out_of_scope(self) -> None:
        summary = self.summary()
        self.assertEqual(summary["parity_share"], 25.0)
        self.assertEqual(summary["in_scope"], 4)
        self.assertEqual(summary["by_area"]["epochs"]["in_scope"], 0)

    def test_floor_holds(self) -> None:
        self.assertEqual(pm.check_ratchet(self.summary(), {"parity_share_floor": 24.5, "area_floors": {"io": 25.0}}),
                         [])

    def test_share_below_the_floor_fails(self) -> None:
        problems = pm.check_ratchet(self.summary(), {"parity_share_floor": 30.0, "area_floors": {"io": 26.0}})
        self.assertEqual(len(problems), 2)
        self.assertIn("below the floor of 30.0", problems[0])

    def test_floor_must_follow_a_rising_share(self) -> None:
        problems = pm.check_ratchet(self.summary(), {"parity_share_floor": 20.0, "slack_points": 1.0,
                                                     "area_floors": {"io": 25.0}})
        self.assertEqual(len(problems), 1)
        self.assertIn("raise the floor", problems[0])

    def test_every_area_in_scope_needs_a_floor_and_no_other(self) -> None:
        problems = pm.check_ratchet(self.summary(), {"parity_share_floor": 25.0, "area_floors": {"epochs": 0.0}})
        self.assertTrue(any("area io: no floor" in p for p in problems))
        self.assertTrue(any("area epochs: a floor" in p for p in problems))


class InventoryTests(unittest.TestCase):
    def fake_mne(self) -> types.ModuleType:
        mne = types.ModuleType("mne")
        mne.__version__ = "1.11.0"

        def read_raw():
            """Read."""

        def old():
            """DEPRECATED: use read_raw."""

        class Raw:
            def filter(self):
                """Filter."""

            def copy(self):
                """Copy."""

            @property
            def times(self):
                return 0

        for obj in (read_raw, old, Raw):
            obj.__module__ = "mne.io._raw"
        mne.__all__ = ["read_raw", "old", "io"]
        mne.read_raw = read_raw
        mne.old = old
        io = types.ModuleType("mne.io")
        io.__all__ = ["Raw", "read_raw"]
        io.Raw = Raw
        io.read_raw = read_raw
        mne.io = io
        return mne

    def test_canonical_names_methods_and_deprecation(self) -> None:
        mne = self.fake_mne()
        modules = {"mne": mne, "mne.io": mne.io}
        originals = (parity_inventory.MNE_NAMESPACES, parity_inventory.MNE_METHOD_CLASSES,
                     parity_inventory.importlib.import_module)
        try:
            parity_inventory.MNE_NAMESPACES = ["mne", "mne.io"]
            parity_inventory.MNE_METHOD_CLASSES = ["mne.io.Raw"]
            parity_inventory.importlib.import_module = lambda name: modules[name]
            records = parity_inventory.mne_inventory(mne)
        finally:
            (parity_inventory.MNE_NAMESPACES, parity_inventory.MNE_METHOD_CLASSES,
             parity_inventory.importlib.import_module) = originals
        names = {record["python"]: record for record in records}
        # read_raw is exported twice and listed once, under the first namespace
        self.assertEqual(sorted(names), ["mne.io.Raw", "mne.io.Raw.copy", "mne.io.Raw.filter", "mne.old",
                                         "mne.read_raw"])
        self.assertTrue(names["mne.old"]["deprecated"])
        self.assertEqual(names["mne.io.Raw.filter"]["kind"], "method")
        self.assertEqual(names["mne.io.Raw.filter"]["namespace"], "mne.io.Raw")


if __name__ == "__main__":
    unittest.main()
