#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Tests for the per-library Qt usage audit.
"""Tests for ``scripts/quality/audit_qt_usage.py``."""

from __future__ import annotations

import copy
import importlib.util
import json
import sys
import tempfile
import unittest
from pathlib import Path

_SCRIPT_PATH = Path(__file__).resolve().parents[1] / "audit_qt_usage.py"
sys.path.insert(0, str(_SCRIPT_PATH.parent))
_spec = importlib.util.spec_from_file_location("audit_qt_usage", _SCRIPT_PATH)
assert _spec is not None and _spec.loader is not None
audit = importlib.util.module_from_spec(_spec)
sys.modules["audit_qt_usage"] = audit
_spec.loader.exec_module(audit)

POLICY = {"scan_root": "src/libs/mne", "qt_by_design": [], "kept": {}, "ceilings": {}}


def make_repo(root: Path, files: dict[str, str]) -> None:
    for relative, text in files.items():
        path = root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")


class CountTests(unittest.TestCase):
    def test_counts_qt_identifiers_by_category_only_in_code(self) -> None:
        counts = audit.count_tokens(
            '#include <QString>\n'
            '// QList in a comment\n'
            'QString name = "QVector in a string";\n'
            'QSharedPointer<QFile> file; qDebug() << name; qint64 n = 0; emit changed();\n'
            'dispatch_qos(QOS_CLASS_DEFAULT);\n')
        self.assertEqual(counts, {"strings": 1, "smart_pointers": 1, "files": 1, "logging": 1, "global": 1,
                                  "objects_signals": 1})

    def test_nested_libraries_and_public_headers_are_separate(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            make_repo(root, {
                "src/libs/mne/acq/CMakeLists.txt": "add_library(mne_acq a.cpp)\n",
                "src/libs/mne/acq/a.h": "int a();\n",
                "src/libs/mne/acq/fiff/CMakeLists.txt":
                    "set(QT_REQUIRED_COMPONENTS Core)\nadd_library(mne_acq_fiff b.cpp)\n",
                "src/libs/mne/acq/fiff/b.h": "#include <QString>\nQString b();\n",
                "src/libs/mne/acq/fiff/detail/c.h": "#include <QList>\nQList<int> c();\n",
            })
            report = audit.build_report(root, POLICY)
        self.assertEqual(report["summary"]["qt_free"], ["acq"])
        fiff = report["libraries"]["acq/fiff"]
        self.assertEqual((fiff["tokens"], fiff["public_header_includes"], fiff["modules"]), (2, 1, ["Core"]))


class CeilingTests(unittest.TestCase):
    def test_qt_free_library_fails_on_a_single_qstring(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            make_repo(root, {"src/libs/mne/acq/CMakeLists.txt": "add_library(mne_acq a.cpp)\n",
                             "src/libs/mne/acq/a.cpp": "int a() { return 0; }\n"})
            policy = copy.deepcopy(POLICY)
            policy["ceilings"] = audit.current_ceilings(audit.build_report(root, policy))
            self.assertEqual(audit.check_ceilings(audit.build_report(root, policy), policy), [])

            (root / "src/libs/mne/acq/a.cpp").write_text("QString a() { return {}; }\n", encoding="utf-8")
            self.assertEqual(audit.check_ceilings(audit.build_report(root, policy), policy),
                             ["acq: tokens 1 > ceiling 0"])

    def test_a_category_cannot_grow_while_the_total_stays(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            make_repo(root, {"src/libs/mne/disp/CMakeLists.txt": "add_library(mne_disp a.cpp)\n",
                             "src/libs/mne/disp/a.cpp": "QString a; QString b;\n"})
            policy = copy.deepcopy(POLICY)
            policy["ceilings"] = audit.current_ceilings(audit.build_report(root, policy))
            self.assertEqual(policy["ceilings"]["disp"]["by_category"], {"strings": 2})

            (root / "src/libs/mne/disp/a.cpp").write_text("QString a; QVector<int> b;\n", encoding="utf-8")
            self.assertEqual(audit.check_ceilings(audit.build_report(root, policy), policy),
                             ["disp: containers 1 > ceiling 0"])

    def test_new_module_and_new_library_fail(self) -> None:
        report = {"libraries": {"a": {"tokens": 1, "public_header_includes": 0, "modules": ["Core", "Gui"]},
                                "b": {"tokens": 0, "public_header_includes": 0, "modules": []}}}
        policy = {"ceilings": {"a": {"tokens": 1, "public_header_includes": 0, "modules": ["Core"]}}}
        self.assertEqual(audit.check_ceilings(report, policy),
                         ["a: links Qt Gui, not allowed by its ceiling", "b: no ceiling"])


UNIT_POLICY = {**POLICY, "exclude_path_fragments": {"/FormFiles/": ""},
               "tools": {"scan_root": "src/tools", "depth": 2, "kept": {}, "ceilings": {}},
               "applications": {"scan_root": "src/apps", "depth": 1, "split": ["mne_analyze/plugins"], "kept": {},
                                "ceilings": {}},
               "examples": {"scan_root": "src/examples", "depth": 1, "qt_free": True,
                            "backend_host_files": {"ex_window/window_qt.cpp": "the Qt host"}, "kept": {}, "ceilings": {}}}
QT_CMAKE = "set(QT_REQUIRED_COMPONENTS Core Widgets)\nadd_executable(app main.cpp)\n"


def seed(root: Path) -> dict:
    """UNIT_POLICY with every ceiling at today's count of the synthetic tree under *root*."""
    policy = copy.deepcopy(UNIT_POLICY)
    report = audit.build_report(root, policy)
    for scope in audit.UNIT_SCOPES:
        policy[scope]["ceilings"] = audit.current_unit_ceilings(report[scope])
    return policy


class UiClassificationTests(unittest.TestCase):
    def test_widgets_gui_opengl_and_svg_headers_are_ui(self) -> None:
        for header in ("QtWidgets", "QtWidgets/QGridLayout", "QtGui", "QWidget", "QDockWidget", "QColor", "QPainter",
                       "QVBoxLayout", "QFileDialog", "QAction", "QApplication", "QStandardItemModel", "QMouseEvent",
                       "QOpenGLWidget", "QSvgRenderer", "QRhiWidget", "QVector3D", "QTextEdit"):
            self.assertTrue(audit.is_ui_include(header), header)
        for header in ("QString", "QtCore/qglobal", "QtGlobal", "QtMath", "QFile", "QJsonObject", "QStringView",
                       "QCoreApplication", "QTextStream", "QAbstractTableModel", "QRect", "QMimeData", "QEvent",
                       "QThread", "QStandardPaths", "QSignalBlocker", "QtCore/QtPlugin"):
            self.assertFalse(audit.is_ui_include(header), header)

    def test_ui_files_include_or_use_a_ui_class_have_a_form_or_host_viz_qt(self) -> None:
        cases = {
            "#include <QWidget>\nint a;\n": (True, True),
            "class QWidget;\nvoid show(QWidget* parent);\n": (True, True),
            '#include "ui_mainwindow.h"\nint a;\n': (True, True),
            "#include <mne/viz/backends/qt/kit/panelwidget.h>\nint a;\n": (True, True),
            "using namespace mne::viz::qt;\n": (True, True),
            "#include <QFile>\nQFile file;\n": (True, False),
            "#include <QtCore/qglobal.h>\nint a;\n": (True, False),
            "// QWidget in a comment\nconst char* s = \"QPainter\";\nint qGain;\n": (False, False),
        }
        for text, (qt, ui) in cases.items():
            info = audit.classify_source(text)
            self.assertEqual((info["qt"], info["ui"]), (qt, ui), text)

    def test_header_and_source_share_the_verdict_and_forms_make_ui_files(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            make_repo(root, {
                "src/apps/mne_x/CMakeLists.txt": QT_CMAKE,
                "src/apps/mne_x/view.h": "#include <QWidget>\nclass View : public QWidget {};\n",
                "src/apps/mne_x/view.cpp": '#include "view.h"\nQString title;\n',
                "src/apps/mne_x/dialog.cpp": "QString text;\n",
                "src/apps/mne_x/dialog.ui": "<ui/>\n",
                "src/apps/mne_x/plugin.cpp": "QString name;\n",
                "src/apps/mne_x/FormFiles/plugin.ui": "<ui/>\n",
                "src/apps/mne_x/model.cpp": "QList<int> rows;\n",
                "src/apps/mne_x/plain.cpp": "int a;\n",
            })
            unit = audit.build_report(root, UNIT_POLICY)["applications"]["units"]["mne_x"]
        self.assertEqual((unit["ui_files"], unit["non_ui_files"], unit["files"]), (4, 1, 6))
        self.assertEqual((unit["tokens"], unit["non_ui_tokens"], unit["ui_replaceable_tokens"]), (5, 1, 0))
        self.assertEqual(unit["modules"], ["Core", "Widgets"])

    def test_tools_and_scan_plugins_are_units(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            make_repo(root, {
                "src/tools/CMakeLists.txt": "add_subdirectory(conversion)\n",
                "src/tools/conversion/CMakeLists.txt": "add_subdirectory(mne_a)\n",
                "src/tools/conversion/mne_a/CMakeLists.txt": "add_executable(mne_a main.cpp)\n",
                "src/tools/conversion/mne_a/main.cpp": "struct Sensor { double qGain; };\n",
                "src/apps/mne_scan/CMakeLists.txt": QT_CMAKE,
                "src/apps/mne_scan/main.cpp": "#include <QApplication>\n",
                "src/apps/mne_analyze/plugins/CMakeLists.txt": "add_subdirectory(averaging)\n",
                "src/apps/mne_analyze/plugins/averaging/CMakeLists.txt":
                    "target_link_libraries(averaging Qt${QT_VERSION_MAJOR}::Core)\n",
                "src/apps/mne_analyze/plugins/averaging/averaging.cpp": "QSharedPointer<int> p;\n",
            })
            report = audit.build_report(root, UNIT_POLICY)
        self.assertEqual(list(report["tools"]["units"]), ["conversion/mne_a"])
        self.assertEqual(report["tools"]["summary"]["with_qt"], [])
        apps = report["applications"]["units"]
        self.assertEqual(list(apps), ["mne_analyze/plugins/averaging", "mne_scan"])
        self.assertEqual((apps["mne_scan"]["ui_files"], apps["mne_scan"]["modules"]), (1, ["Core", "Widgets"]))
        plugin = apps["mne_analyze/plugins/averaging"]
        self.assertEqual((plugin["non_ui_files"], plugin["non_ui_tokens"], plugin["modules"]), (1, 1, ["Core"]))


class UnitCeilingTests(unittest.TestCase):
    """AC-T10.8-1: a Qt token added to a Qt-free tool or to a non-UI file of an application fails CI."""

    def test_qt_free_tool_fails_on_a_single_qstring(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            make_repo(root, {"src/tools/conversion/mne_a/CMakeLists.txt": "add_executable(mne_a main.cpp)\n",
                             "src/tools/conversion/mne_a/main.cpp": "int main() { return 0; }\n"})
            policy = seed(root)
            self.assertEqual(policy["tools"]["ceilings"], {"conversion/mne_a": {"qt_free": True}})
            self.assertEqual(audit.check_ceilings(audit.build_report(root, policy), policy), [])

            (root / "src/tools/conversion/mne_a/main.cpp").write_text(
                "int main() { QString s; return 0; }\n", encoding="utf-8")
            self.assertEqual(audit.check_ceilings(audit.build_report(root, policy), policy),
                             ["src/tools/conversion/mne_a: was Qt-free, now 1 Qt tokens in 1 files"])

    def test_qt_free_tool_fails_on_a_qt_link_or_include(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            make_repo(root, {"src/tools/conversion/mne_a/CMakeLists.txt": "add_executable(mne_a main.cpp)\n",
                             "src/tools/conversion/mne_a/main.cpp": "int main() { return 0; }\n"})
            policy = seed(root)
            (root / "src/tools/conversion/mne_a/CMakeLists.txt").write_text(
                "add_executable(mne_a main.cpp)\ntarget_link_libraries(mne_a Qt6::Core)\n", encoding="utf-8")
            self.assertEqual(audit.check_ceilings(audit.build_report(root, policy), policy),
                             ["src/tools/conversion/mne_a: was Qt-free, now 0 Qt tokens in 0 files, links Qt Core"])
            (root / "src/tools/conversion/mne_a/CMakeLists.txt").write_text(
                "add_executable(mne_a main.cpp)\n", encoding="utf-8")
            (root / "src/tools/conversion/mne_a/main.cpp").write_text(
                "#include <QWidget>\nint main() { return 0; }\n", encoding="utf-8")
            self.assertEqual(audit.check_ceilings(audit.build_report(root, policy), policy),
                             ["src/tools/conversion/mne_a: was Qt-free, now 0 Qt tokens in 1 files"])

    def test_one_qt_token_in_a_non_ui_application_file_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            make_repo(root, {"src/apps/mne_x/CMakeLists.txt": QT_CMAKE,
                             "src/apps/mne_x/window.cpp": "#include <QWidget>\nQWidget w; QString title;\n",
                             "src/apps/mne_x/model.cpp": "QString name;\n",
                             "src/apps/mne_x/io.cpp": "int read();\n"})
            policy = seed(root)
            self.assertEqual(policy["applications"]["ceilings"]["mne_x"],
                             {"tokens": 3, "non_ui_tokens": 1, "non_ui_files": 1, "modules": ["Core", "Widgets"],
                              "by_category": {"gui": 1, "strings": 2}})
            self.assertEqual(audit.check_ceilings(audit.build_report(root, policy), policy), [])

            (root / "src/apps/mne_x/model.cpp").write_text("QString name; QString path;\n", encoding="utf-8")
            self.assertEqual(audit.check_ceilings(audit.build_report(root, policy), policy),
                             ["src/apps/mne_x: tokens 4 > ceiling 3", "src/apps/mne_x: non_ui_tokens 2 > ceiling 1",
                              "src/apps/mne_x: strings 3 > ceiling 2"])

            # Moving a QString from a UI file into a Qt-free non-UI file keeps the total but not the split.
            (root / "src/apps/mne_x/model.cpp").write_text("QString name;\n", encoding="utf-8")
            (root / "src/apps/mne_x/window.cpp").write_text("#include <QWidget>\nQWidget w;\n", encoding="utf-8")
            (root / "src/apps/mne_x/io.cpp").write_text("QString read();\n", encoding="utf-8")
            self.assertEqual(audit.check_ceilings(audit.build_report(root, policy), policy),
                             ["src/apps/mne_x: non_ui_tokens 2 > ceiling 1",
                              "src/apps/mne_x: non_ui_files 2 > ceiling 1"])

    def test_a_ui_file_may_gain_ui_qt_only_within_the_token_ceiling(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            make_repo(root, {"src/apps/mne_x/CMakeLists.txt": QT_CMAKE,
                             "src/apps/mne_x/window.cpp": "#include <QWidget>\nQWidget w; QString a; QString b;\n"})
            policy = seed(root)
            (root / "src/apps/mne_x/window.cpp").write_text(
                "#include <QWidget>\nQWidget w; QLabel a; QString b;\n", encoding="utf-8")
            self.assertEqual(audit.check_ceilings(audit.build_report(root, policy), policy),
                             ["src/apps/mne_x: other 1 > ceiling 0"])

    def test_every_example_is_qt_free_without_a_ceiling(self) -> None:
        """AC-T10.11-1: an example with a Qt token, include or module fails, a new one too."""
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            make_repo(root, {"src/examples/ex_a/CMakeLists.txt": "add_executable(ex_a main.cpp)\n",
                             "src/examples/ex_a/main.cpp": "int main() { return 0; }\n"})
            policy = copy.deepcopy(UNIT_POLICY)
            self.assertEqual(audit.check_ceilings(audit.build_report(root, policy), policy), [])
            make_repo(root, {"src/examples/ex_b/CMakeLists.txt": "add_executable(ex_b main.cpp)\n",
                             "src/examples/ex_b/main.cpp": "int main(int c, char** v) { QCoreApplication a(c, v); }\n",
                             "src/examples/ex_c/CMakeLists.txt": "target_link_libraries(ex_c Qt6::Core)\n"})
            self.assertEqual(audit.check_ceilings(audit.build_report(root, policy), policy),
                             ["src/examples/ex_b: must be Qt-free, now 1 Qt tokens in 1 files",
                              "src/examples/ex_c: must be Qt-free, now 0 Qt tokens in 0 files, links Qt Core"])

    def test_backend_host_file_may_name_viz_qt_but_no_qt(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            host = ("#include <mne/viz/backends/qt/viz_qt.h>\n"
                    "std::unique_ptr<WorkbenchHost> make() { return std::make_unique<viz::qt::QtWorkbenchHost>(); }\n")
            make_repo(root, {"src/examples/ex_window/CMakeLists.txt": "add_library(ex_window window_qt.cpp)\n",
                             "src/examples/ex_window/window_qt.cpp": host})
            policy = copy.deepcopy(UNIT_POLICY)
            self.assertEqual(audit.check_ceilings(audit.build_report(root, policy), policy), [])
            make_repo(root, {"src/examples/ex_window/window_qt.cpp": "#include <QApplication>\n" + host,
                             "src/examples/ex_window/other.cpp": host})
            self.assertEqual(audit.check_ceilings(audit.build_report(root, policy), policy),
                             ["src/examples/ex_window: must be Qt-free, now 0 Qt tokens in 2 files"])

    def test_new_unit_needs_a_ceiling(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            make_repo(root, {"src/tools/info/mne_a/CMakeLists.txt": "add_executable(mne_a main.cpp)\n"})
            policy = seed(root)
            make_repo(root, {"src/tools/info/mne_b/CMakeLists.txt": "add_executable(mne_b main.cpp)\n"})
            self.assertEqual(audit.check_ceilings(audit.build_report(root, policy), policy),
                             ["src/tools/info/mne_b: no ceiling"])


class RepositoryTests(unittest.TestCase):
    def test_repository_is_within_ceilings_and_ceilings_are_tight(self) -> None:
        policy = json.loads(audit.POLICY_FILE.read_text(encoding="utf-8"))
        report = audit.build_report()
        self.assertEqual(report, audit.build_report())
        self.assertEqual(audit.check_ceilings(report, policy), [])
        # A ceiling left above the current count would let removed Qt creep back unnoticed.
        self.assertEqual(policy["ceilings"], audit.current_ceilings(report))
        for scope in audit.UNIT_SCOPES:
            if policy[scope].get("qt_free"):
                self.assertEqual(report[scope]["summary"]["with_qt"], [], scope)
                continue
            self.assertEqual(policy[scope]["ceilings"], audit.current_unit_ceilings(report[scope]), scope)

    def test_every_tool_and_application_is_a_unit(self) -> None:
        report = audit.build_report()
        tools = {path.parent.relative_to(audit.REPO_ROOT / "src/tools").as_posix()
                 for path in (audit.REPO_ROOT / "src/tools").glob("*/*/CMakeLists.txt")}
        self.assertEqual(set(report["tools"]["units"]), tools)
        self.assertIn("mne_scan", report["applications"]["units"])
        self.assertIn("mne_browse", report["applications"]["units"])
        examples = {path.parent.name for path in (audit.REPO_ROOT / "src/examples").glob("*/CMakeLists.txt")}
        self.assertEqual(set(report["examples"]["units"]), examples)


if __name__ == "__main__":
    unittest.main()
