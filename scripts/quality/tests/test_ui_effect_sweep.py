#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Fixtures for the UI effect sweep.
"""Fixtures for ``ui_effect_sweep.py``: images, the comparison of drawings and states, the changes made to each kind of
control, how a trial is judged and the reports."""

from __future__ import annotations

import importlib.util
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path
from unittest.mock import patch

_QUALITY_DIR = Path(__file__).resolve().parent.parent


def _load(name: str):
    spec = importlib.util.spec_from_file_location(name, _QUALITY_DIR / f"{name}.py")
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


sweep = _load("ui_effect_sweep")


def _image(width: int, height: int, color=(10, 20, 30)) -> "sweep.Image":
    return sweep.Image(width, height, bytes(color) * (width * height))


def _with_pixels(image, pixels, color=(250, 250, 250)):
    data = bytearray(image.rgb)
    for x, y in pixels:
        offset = (y * image.width + x) * 3
        data[offset:offset + 3] = bytes(color)
    return sweep.Image(image.width, image.height, bytes(data))


def _png_with_filter(image, kind: int) -> bytes:
    """A PNG of @p image whose rows are all filtered with @p kind (1 Sub, 2 Up), as mne_viz filters with Sub."""
    stride = image.width * 3
    rows = []
    previous = bytes(stride)
    for y in range(image.height):
        row = image.rgb[y * stride:(y + 1) * stride]
        if kind == 1:
            filtered = bytes((row[i] - (row[i - 3] if i >= 3 else 0)) & 0xFF for i in range(stride))
        else:
            filtered = bytes((row[i] - previous[i]) & 0xFF for i in range(stride))
        rows.append(bytes([kind]) + filtered)
        previous = row

    def chunk(tag: bytes, payload: bytes) -> bytes:
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF)

    header = struct.pack(">IIBBBBB", image.width, image.height, 8, 2, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(b"".join(rows))) + chunk(b"IEND", b"")


class ImageTests(unittest.TestCase):
    def test_png_round_trip(self):
        image = _with_pixels(_image(7, 5), [(0, 0), (6, 4), (3, 2)], (1, 128, 255))
        self.assertEqual(sweep.decode_png(sweep.encode_png(image)), image)

    def test_decodes_the_filters_mne_viz_writes(self):
        image = _with_pixels(_image(9, 4, (200, 3, 77)), [(1, 1), (8, 3)], (5, 250, 9))
        for kind in (1, 2):
            self.assertEqual(sweep.decode_png(_png_with_filter(image, kind)), image, f"filter {kind}")

    def test_rejects_other_files(self):
        with self.assertRaises(ValueError):
            sweep.decode_png(b"GIF89a")

    def test_files(self):
        image = _with_pixels(_image(4, 3), [(2, 1)])
        with tempfile.TemporaryDirectory(dir=_QUALITY_DIR) as folder:
            path = Path(folder) / "a" / "b.png"
            sweep.write_png(path, image)
            self.assertEqual(sweep.read_png(path), image)

    def test_crop_and_downscale(self):
        image = _with_pixels(_image(20, 10), [(5, 5)])
        cut = sweep.crop(image, (5, 5, 6, 6), margin=1)
        self.assertEqual((cut.width, cut.height), (3, 3))
        self.assertEqual(cut.pixel(1, 1), (250, 250, 250))
        self.assertEqual(sweep.downscale(image), image)
        wide = _image(1000, 4)
        self.assertEqual((sweep.downscale(wide).width, sweep.downscale(wide).height), (500, 2))


class CompareTests(unittest.TestCase):
    def test_identical_drawings_do_not_differ(self):
        difference = sweep.compare(_image(30, 30), _image(30, 30))
        self.assertFalse(difference.visible)
        self.assertEqual(difference.changed, 0)
        self.assertIsNone(difference.box)

    def test_small_noise_is_below_the_tolerance(self):
        noisy = _image(30, 30, (12, 22, 32))
        self.assertFalse(sweep.compare(_image(30, 30), noisy).visible)

    def test_a_changed_region_is_visible_with_its_box(self):
        after = _with_pixels(_image(40, 40), [(x, y) for x in range(10, 20) for y in range(5, 8)])
        difference = sweep.compare(_image(40, 40), after)
        self.assertTrue(difference.visible)
        self.assertEqual(difference.changed, 30)
        self.assertEqual(difference.box, (10, 5, 20, 8))

    def test_a_few_pixels_are_not_a_visible_change(self):
        after = _with_pixels(_image(40, 40), [(1, 1), (2, 2)])
        self.assertFalse(sweep.compare(_image(40, 40), after).visible)

    def test_pixels_that_change_by_themselves_are_left_out(self):
        moving = [(x, 0) for x in range(40)]
        first = _image(40, 40)
        second = _with_pixels(first, moving)
        dynamic = sweep.changed_mask(first, second)
        after = _with_pixels(first, moving, (0, 255, 0))
        self.assertFalse(sweep.compare(first, after, dynamic).visible)
        self.assertTrue(sweep.compare(first, after).visible)

    def test_a_resized_drawing_is_visible(self):
        self.assertTrue(sweep.compare(_image(10, 10), _image(12, 10)).visible)

    def test_stale_dynamic_mask_after_resize_cannot_hide_changes(self):
        before = _image(40, 40)
        after = _with_pixels(before, [(x, 39) for x in range(40)])
        for backend in (None, sweep.np):
            with patch.object(sweep, "np", backend):
                for old_size in (800, 3200):
                    difference = sweep.compare(before, after, [True] * old_size)
                    self.assertEqual(difference.changed, 40)
                    self.assertEqual(difference.box, (0, 39, 40, 40))

    def test_mask_only_applies_to_the_baseline_geometry(self):
        profile = sweep.Profile("app", "Test", [], [], [])
        trial = sweep.Sweep("app", profile, Path("app"), Path("."), False, False, False)
        baseline = {"tile": _image(40, 20)}
        moving = {"tile": _image(40, 20, (250, 250, 250))}
        with patch.object(trial, "shoot", side_effect=[baseline, moving, baseline, moving]), \
                patch.object(trial, "inspect", return_value={}), patch.object(sweep.time, "sleep"):
            trial.baseline()
        self.assertFalse(trial.changed_tiles(baseline, moving))
        changes = trial.changed_tiles({"tile": _image(20, 40)}, {"tile": _image(20, 40, (250, 250, 250))})
        self.assertEqual(changes["tile"].changed, 800)

    def test_merge_masks(self):
        self.assertIsNone(sweep.merge_masks([None]))
        self.assertEqual(sweep.merge_masks([[True, False], [False, False], None]), [True, False])


class StateTests(unittest.TestCase):
    def test_flatten(self):
        self.assertEqual(sweep.flatten({"a": {"b": [1, {"c": 2}]}, "d": []}), {"/a/b/0": 1, "/a/b/1/c": 2, "/d": []})

    def test_shown_state_leaves_out_the_window_itself(self):
        inspected = {"tiles": [{"id": "brain"}], "state": {"view": {"layers": {"helmet": True}}}, "history": {"undo": ["x"]}, "toasts": ["Saved"],
                     "dialog": None, "theme": "light", "layout": {"step": "results"}}
        self.assertEqual(sweep.shown_state(inspected), {"/tiles/0/id": "brain", "/state/view/layers/helmet": True})

    def test_state_changes_without_volatile_paths(self):
        before = {"/a": 1, "/b": 2, "/t": 0.1}
        after = {"/a": 1, "/b": 3, "/t": 0.2, "/c": 4}
        self.assertEqual(sweep.state_changes(before, after), ["/b", "/c", "/t"])
        self.assertEqual(sweep.state_changes(before, after, ["/t"]), ["/b", "/c"])


class ControlTests(unittest.TestCase):
    def test_changes_of_each_kind(self):
        self.assertEqual(sweep.changes_of({"kind": "bool", "value": False}), [("False -> True", True, False)])
        self.assertEqual(sweep.changes_of({"kind": "int", "value": 5, "minimum": 0, "maximum": 10, "step": 1}), [("5 -> 6", 6, 5)])
        # At its maximum a number steps down
        self.assertEqual(sweep.changes_of({"kind": "double", "value": 1.0, "minimum": 0.0, "maximum": 1.0, "step": 0.5})[0][1], 0.5)
        self.assertEqual(sweep.changes_of({"kind": "int", "value": 0, "minimum": 0, "maximum": 0, "step": 1}), [])
        choices = [{"value": "a"}, {"value": "b"}, {"value": "c"}]
        self.assertEqual([change[1] for change in sweep.changes_of({"kind": "choice", "value": "b", "choices": choices})], ["a", "c"])
        self.assertEqual([change[1:] for change in sweep.changes_of({"kind": "stepper", "value": "10 s"})], [("inc", "dec"), ("dec", "inc")])
        self.assertEqual(sweep.changes_of({"kind": "action"}), [("press", None, None)])
        self.assertEqual(sweep.changes_of({"kind": "text", "value": "x"}), [])

    def test_unsafe_buttons(self):
        for label in ("Open file\u2026", "Save as", "Export report", "Quit", "Start recording", "Browse"):
            self.assertTrue(sweep.unsafe({"label": label, "key": "x"}), label)
        self.assertTrue(sweep.unsafe({"label": "Go", "key": "file.open"}))
        self.assertFalse(sweep.unsafe({"label": "Compute source estimate", "key": "analyze.results.apply_inverse"}))
        self.assertFalse(sweep.unsafe({"label": "Fit", "key": "coreg.fit"}))

    def test_view_surfaces(self):
        self.assertTrue(sweep.is_view_surface("inspector:view"))
        self.assertTrue(sweep.is_view_surface("tile:brain"))
        self.assertFalse(sweep.is_view_surface("side"))


class ClassifyTests(unittest.TestCase):
    def judge(self, control, surface="inspector:view", pixels=0, tiles=(), reported=(), value_changed=True, toast="", dialog=False, action=False):
        return sweep.classify(control, surface, pixels, list(tiles), list(reported), value_changed, toast, dialog, action)[0]

    def test_a_visible_change(self):
        self.assertEqual(self.judge({"kind": "bool"}, pixels=900, tiles=["brain"]), "visible")

    def test_a_layer_that_reports_a_change_but_draws_nothing_is_flagged(self):
        self.assertEqual(self.judge({"kind": "bool"}, reported=["/state/view/layers/helmet"]), "state_not_shown")

    def test_a_view_control_that_changes_only_itself_is_flagged(self):
        self.assertEqual(self.judge({"kind": "bool"}), "view_unchanged")

    def test_a_parameter_of_a_button_is_not_flagged(self):
        self.assertEqual(self.judge({"kind": "double"}, surface="side", action=True), "parameter")
        self.assertEqual(self.judge({"kind": "double"}, surface="side", action=False), "view_unchanged")

    def test_an_option_of_the_active_tool_is_a_parameter(self):
        # The label of the next annotation, the snap of the measure tool: they act when the tool is used
        self.assertEqual(self.judge({"kind": "choice"}, surface="context"), "parameter")
        self.assertEqual(self.judge({"kind": "bool"}, surface="context", pixels=600, tiles=["raw"]), "visible")
        self.assertEqual(self.judge({"kind": "action"}, surface="context", value_changed=False), "no_effect")

    def test_feedback_and_dialogs_explain(self):
        self.assertEqual(self.judge({"kind": "action"}, toast="No raw data open", value_changed=False), "feedback")
        self.assertEqual(self.judge({"kind": "menu"}, dialog=True, value_changed=False), "dialog")

    def test_a_tile_header_that_changes_is_visible(self):
        self.assertEqual(self.judge({"kind": "action"}, surface="side", reported=["/state/tiles/0/badge", "/state/view/selection"], value_changed=False), "visible")

    def test_a_job_that_starts_is_feedback(self):
        self.assertEqual(self.judge({"kind": "action"}, surface="side", reported=["/state/job/label", "/state/job/command"], value_changed=False), "feedback")

    def test_a_button_that_does_nothing_is_flagged(self):
        self.assertEqual(self.judge({"kind": "action"}, surface="side", value_changed=False, action=True), "no_effect")

    def test_flagged_trials(self):
        trial = sweep.Trial("analyze", "sample", "inspector:view", "layer:helmet", "Helmet", "bool", outcome="state_not_shown")
        self.assertTrue(trial.flagged)
        trial.outcome = "disabled_with_reason"
        self.assertFalse(trial.flagged)


class WheelTests(unittest.TestCase):
    def test_a_section_that_moves_its_content_is_flagged(self):
        outcome, _ = sweep.judge_wheel("inspector:playback", "target", 4000, False)
        self.assertEqual(outcome, "wheel_moves_fixed_content")
        self.assertIn(outcome, sweep.FLAGGED)

    def test_the_inspector_scrolls(self):
        self.assertEqual(sweep.judge_wheel("inspector:playback", "container", 90000, False)[0], "wheel_scrolls_container")

    def test_tiles_and_panels_may_use_the_wheel(self):
        self.assertEqual(sweep.judge_wheel("tile:brain", "target", 50000, False)[0], "wheel_used")
        self.assertEqual(sweep.judge_wheel("side", "target", 50000, False)[0], "wheel_used")
        self.assertNotIn("wheel_used", sweep.FLAGGED)

    def test_values_stepped_and_nothing_moved(self):
        self.assertEqual(sweep.judge_wheel("inspector:view", "target", 300, True)[0], "wheel_steps_value")
        self.assertEqual(sweep.judge_wheel("inspector:playback", "none", 0, False)[0], "wheel_ignored")
        self.assertEqual(sweep.judge_wheel("inspector:playback", "target", 3, False)[0], "wheel_ignored")


def _panel(height: int, first: int, last: int, width: int = 20):
    """A panel drawing of @p height rows, background but for content rows first..last-1."""
    return _with_pixels(_image(width, height, (255, 255, 255)), [(x, y) for x in range(width) for y in range(first, last) if (x + y) % 3 == 0], (0, 0, 0))


class ScrollTests(unittest.TestCase):
    def test_empty_rows(self):
        panel = _panel(100, 10, 70)
        self.assertEqual(sweep.empty_rows(panel, False), 10)
        self.assertEqual(sweep.empty_rows(panel, True), 30)

    def test_a_panel_that_scrolls_end_to_end(self):
        self.assertEqual(sweep.judge_scroll(_panel(100, 8, 100), _panel(100, 0, 90), _panel(100, 8, 100))[0], "scroll_ends")

    def test_a_gap_after_the_last_item_is_flagged(self):
        outcome, detail = sweep.judge_scroll(_panel(200, 8, 200), _panel(200, 0, 110), _panel(200, 8, 200))
        self.assertEqual(outcome, "scroll_gap")
        self.assertIn("below the last item", detail)

    def test_a_gap_above_the_first_item_is_flagged(self):
        # As the cookbook did: scrolled back up, its first step sits 80 px below the top
        self.assertEqual(sweep.judge_scroll(_panel(200, 8, 200), _panel(200, 0, 190), _panel(200, 88, 200))[0], "scroll_gap")

    def test_not_back_where_it_was_and_content_that_fits(self):
        start = _panel(200, 8, 200)
        moved = _with_pixels(start, [(x, y) for x in range(20) for y in range(100, 110)], (255, 0, 0))
        self.assertEqual(sweep.judge_scroll(start, _panel(200, 0, 190), moved)[0], "scroll_does_not_return")
        self.assertEqual(sweep.judge_scroll(start, start, start)[0], "scroll_fits")
        self.assertIn("scroll_gap", sweep.FLAGGED)


class ShownAsTests(unittest.TestCase):
    def test_a_choice_that_names_what_it_stands_for(self):
        # MNE Analyze's colour map "auto" draws a dSPM estimate with "hot": picking "hot" changes nothing, and it says so
        control = {"kind": "choice", "value": "auto", "choices": [{"value": "auto", "label": "auto (hot)"}, {"value": "hot", "label": "hot"}]}
        self.assertEqual(sweep.shown_as(control, "hot"), "auto (hot)")
        self.assertEqual(sweep.shown_as(control, "mne"), "")
        self.assertEqual(sweep.shown_as({**control, "choices": [{"value": "auto", "label": "auto"}]}, "hot"), "")
        self.assertNotIn("same_as_shown", sweep.FLAGGED)


class MenuTests(unittest.TestCase):
    MENUS = [{"label": "File", "children": [{"id": "browse.open", "label": "Open Raw Data", "shortcut": "Ctrl+O"}, {"separator": True},
                                            {"id": "app.quit", "label": "Quit", "shortcut": "Ctrl+Q"}]},
             {"label": "Edit", "children": [{"id": "edit.undo", "label": "Undo", "shortcut": "Ctrl+Z"}]},
             {"label": "View", "children": [{"label": "Tiles", "children": [{"id": "arrange.tile.raw", "label": "Raw data"}]}]},
             {"label": "Window", "children": [{"id": "ui.layout.reset", "label": "Reset Layout"}]},
             {"label": "Help", "children": [{"id": "app.about", "label": "About"}]}]
    COMMANDS = {"browse.open", "app.quit", "edit.undo", "ui.layout.reset", "app.about"}

    def test_a_complete_menu_bar(self):
        self.assertEqual(sweep.judge_menus(self.MENUS, self.COMMANDS), [])
        self.assertIn("menu_missing", sweep.FLAGGED)
        self.assertIn("menus_complete", sweep.EXPLAINED)

    def test_a_missing_menu(self):
        menus = [menu for menu in self.MENUS if menu["label"] != "Window"]
        self.assertEqual([(outcome, key) for outcome, key, _ in sweep.judge_menus(menus, self.COMMANDS)], [("menu_missing", "menu:Window")])
        # Without undo the Edit menu may be left out
        menus = [menu for menu in self.MENUS if menu["label"] != "Edit"]
        self.assertEqual(sweep.judge_menus(menus, self.COMMANDS), [])

    def test_an_entry_that_is_no_command(self):
        found = sweep.judge_menus(self.MENUS, self.COMMANDS - {"browse.open"})
        self.assertEqual([(outcome, key) for outcome, key, _ in found], [("menu_not_a_command", "menu:browse.open")])
        self.assertIn("File \u203a Open Raw Data", found[0][2])

    def test_two_entries_with_one_shortcut(self):
        menus = [dict(menu) for menu in self.MENUS]
        menus[3] = {"label": "Window", "children": [{"id": "ui.layout.reset", "label": "Reset Layout", "shortcut": "Ctrl+O"}]}
        found = sweep.judge_menus(menus, self.COMMANDS)
        self.assertEqual([(outcome, key) for outcome, key, _ in found], [("shortcut_clash", "shortcut:Ctrl+O")])


class NameTests(unittest.TestCase):
    def test_menu_leaves(self):
        menus = [{"label": "View", "children": [{"label": "Tiles", "children": [{"id": "arrange.tile.brain", "label": "Brain"}]}, {"separator": True},
                                                 {"id": "ui.inspector.toggle", "label": "Inspector"}]}]
        self.assertEqual([(path, item["id"]) for path, item in sweep.menu_leaves(menus)],
                         [("View \u203a Tiles", "arrange.tile.brain"), ("View", "ui.inspector.toggle")])

    def test_names_of_one_thing_agree(self):
        elements = [("tile", "Brain", "tile:brain"), ("menu entry (View › Tiles)", "Brain", sweep.target_of("arrange.tile.brain")),
                    ("menu entry (View)", "Inspector", sweep.target_of("ui.inspector.toggle")), ("command", "Inspector\u2026", sweep.target_of("panel.inspector"))]
        self.assertEqual(sweep.duplicate_names(elements), {})
        self.assertEqual(sweep.duplicate_names([("rail entry", "Inverse", sweep.target_of("rail.inverse")), ("step", "Inverse", sweep.target_of("step.inverse"))]), {})
        # A panel's tab in the dock, its entry in View › Panels and the panels' toggles name one panel each
        elements = [("panel tab", "Files", sweep.target_of("dock.tab.files")), ("menu entry (View \u203a Panels)", "Files", sweep.target_of("dock.show.files")),
                    ("menu entry (View)", "Step Panel", sweep.target_of("ui.sidebar.toggle")), ("command", "Step Panel", sweep.target_of("dock.show.step")),
                    ("panel tab", "Inspector", sweep.target_of("dock.tab.inspector")), ("command", "Inspector", sweep.target_of("panel.inspector"))]
        self.assertEqual(sweep.duplicate_names(elements), {})
        self.assertEqual([sweep.dock_surface(panel) for panel in ("step", "inspector", "files")], ["side", "inspector:", "panel:files"])

    def test_an_action_may_carry_the_name_of_its_step(self):
        elements = [("step", "Filter", sweep.target_of("step.filter")), ("command", "Filter\u2026", "browse.filter")]
        self.assertEqual(sweep.duplicate_names(elements), {})
        elements.append(("tile", "Filter", "tile:filter"))
        self.assertEqual(sweep.duplicate_names(elements), {"filter": ["step 'Filter'", "tile 'Filter'"]})

    def test_menu_entries_are_read_in_their_menu(self):
        elements = [("menu entry (File \u203a Examples)", "fNIRS", "example.fnirs"), ("menu entry (View \u203a Layout)", "fNIRS", "layout.fnirs")]
        self.assertEqual(sweep.duplicate_names(elements), {})
        elements.append(("command", "fNIRS", "palette.fnirs"))
        self.assertEqual(len(sweep.duplicate_names(elements)["fnirs"]), 3)

    def test_a_step_and_the_tab_of_its_panel_are_one_place_when_one_was_visited(self):
        # The short profile visits the step Inverse, not the tab of the step's panel in the dock (dock.tab.step)
        class Window:
            def try_call(self, method, params=None):
                return self.call(method, params), ""

            def call(self, method, params=None):
                if method == "ui.tiles.list":
                    return {"tiles": [{"id": "inverse", "title": "Inverse"}], "side_panel": {"title": "Inverse operator"}}
                if method in ("ui.menus", "ui.commands"):
                    return {}
                navigation = {"steps": [{"key": "step.inverse", "label": "Inverse", "value": True}], "rail": [{"key": "rail.help", "label": "Help"}],
                              "dock": [{"key": "dock.tab.step", "label": "Inverse"}]}
                return {"surfaces": [{"id": params["surface"], "controls": navigation[params["surface"]]}]}

        swept = object.__new__(sweep.Sweep)
        swept.application = Window()
        for visited in ({"step.inverse": "Inverse operator"}, {}):
            swept.panel_of = visited
            elements = swept.elements()
            self.assertEqual(len({target for kind, _, target in elements if kind in ("step", "panel tab")}), 1)

    def test_one_name_for_two_things_is_found(self):
        # The right-hand panel and a tile both called Inspector: View › Inspector opened the panel, not the tile
        elements = [("tile", "Inspector", "tile:files"), ("menu entry (View)", "Inspector", sweep.target_of("ui.inspector.toggle"))]
        self.assertEqual(sweep.duplicate_names(elements), {"inspector": ["menu entry (View) 'Inspector'", "tile 'Inspector'"]})
        self.assertIn("duplicate_name", sweep.FLAGGED)
        self.assertIn("tile_lost", sweep.FLAGGED)


class DataTests(unittest.TestCase):
    def test_the_applications_write_into_a_copy(self):
        with tempfile.TemporaryDirectory(dir=_QUALITY_DIR) as folder:
            shared = Path(folder) / "shared"
            (shared / "subjects" / "sample" / "bem").mkdir(parents=True)
            (shared / "subjects" / "sample" / "bem" / "sample-head.fif").write_bytes(b"head")
            (shared / "MEG").mkdir()
            (shared / "MEG" / "raw.fif").write_bytes(b"r" * 64)
            before = sweep.snapshot(shared)
            copy = sweep.data_copy(shared, Path(folder) / "out" / "data" / "MNE-sample-data", small_bytes=32)
            self.assertEqual(sweep.data_copy(shared, copy), copy)
            self.assertEqual((copy / "subjects" / "sample" / "bem" / "sample-head.fif").read_bytes(), b"head")
            # What an application writes lands in the copy
            (copy / "subjects" / "sample" / "bem" / "sample-head-dense.fif").write_bytes(b"dense")
            (copy / "subjects" / "sample" / "bem" / "sample-head.fif").write_bytes(b"changed")
            self.assertEqual(sweep.data_changes(before, sweep.snapshot(shared)), [])
            self.assertEqual((shared / "subjects" / "sample" / "bem" / "sample-head.fif").read_bytes(), b"head")

    def test_a_change_of_the_shared_data_is_found(self):
        before = {"a": (1, 1), "b": (2, 2)}
        after = {"a": (1, 5), "c": (3, 3)}
        self.assertEqual(sweep.data_changes(before, after), ["written: a", "made: c", "removed: b"])

    def test_writing_buttons_are_not_pressed(self):
        self.assertTrue(sweep.unsafe({"label": "Apply bad channels to the file", "key": "bads.apply"}))
        self.assertTrue(sweep.unsafe({"label": "Continue in MNE Analyze", "key": "action.inspect.handover.analyze"}))


class ReportTests(unittest.TestCase):
    def test_reports(self):
        trials = [sweep.Trial("analyze", "sample", "inspector:view", "layer:helmet", "Helmet", "bool", change="False -> True", outcome="state_not_shown",
                              detail="the window reports a change", images={"brain:before": "analyze/a.png"}),
                  sweep.Trial("analyze", "sample", "inspector:view", "layer:bem", "BEM surfaces", "bool", outcome="disabled_with_reason",
                              reason="No BEM: open a -bem.fif"),
                  sweep.Trial("analyze", "sample", "inspector:view", "views", "Views", "choice", change="1 -> 2", outcome="visible")]
        self.assertEqual(sweep.counts(trials), {"disabled_with_reason": 1, "state_not_shown": 1, "visible": 1})
        with tempfile.TemporaryDirectory(dir=_QUALITY_DIR) as folder:
            document = sweep.write_reports(Path(folder), "analyze", "MNE Analyze", trials, ["a note"])
            self.assertEqual(document["flagged"], 1)
            text = (Path(folder) / "analyze.md").read_text(encoding="utf-8")
            self.assertIn("**1 flagged**", text)
            self.assertIn("![brain:before](analyze/a.png)", text)
            self.assertIn("No BEM: open a -bem.fif", text)
            self.assertIn("| [MNE Analyze](analyze.md) | **1** |", sweep.summary([document]))

    def test_profiles_name_every_application(self):
        known = sweep.profiles(Path("sample"))
        self.assertEqual(sorted(known), ["analyze", "anonymize", "browse", "digitize", "inspect", "launcher", "scan"])
        for name, profile in known.items():
            self.assertTrue(profile.states and profile.reduced, name)


if __name__ == "__main__":
    unittest.main()
