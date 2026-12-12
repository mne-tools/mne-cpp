#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Tests for the converter of Qt Test programs to the test framework of MNE-CPP.
"""Tests for ``scripts/quality/port_qtest.py``: a small Qt Test file and its CMake file against the expected output
(``fixtures/port_qtest``), the report of the Qt left, the refusal of tests of Qt user-interface code, custom main
functions and the registration of a Qt-free test outside the Qt-only part of ``src/tests/CMakeLists.txt``."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path

_SCRIPT_PATH = Path(__file__).resolve().parents[1] / "port_qtest.py"
sys.path.insert(0, str(_SCRIPT_PATH.parent))
_spec = importlib.util.spec_from_file_location("port_qtest", _SCRIPT_PATH)
assert _spec is not None and _spec.loader is not None
port = importlib.util.module_from_spec(_spec)
sys.modules["port_qtest"] = port
_spec.loader.exec_module(port)

FIXTURES = Path(__file__).resolve().parent / "fixtures" / "port_qtest"

QT_FREE_TEST = """\
#include <mne/base/sha256.h>
#include <QtTest>

class TestHash : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void sizes_data()
    {
        QTest::addColumn<int>("n");
        QTest::newRow("one") << 1;
    }
    void sizes()
    {
        QFETCH(int, n);
        QVERIFY(n > 0);
    }
};

QTEST_GUILESS_MAIN(TestHash)
#include "test_hash.moc"
"""

TESTS_CMAKE = """\
add_subdirectory(test_mne_test)

# The tests below are QtTest programs.
if(NOT MNE_BUILD_QT)
  return()
endif()

add_subdirectory(test_a)
add_subdirectory(test_hash)
"""


class FixtureTests(unittest.TestCase):
    def test_qt_test_file_becomes_the_expected_file(self) -> None:
        result = port.convert_source((FIXTURES / "test_example.cpp").read_text(encoding="utf-8"))
        self.assertEqual(result.text, (FIXTURES / "test_example.expected.cpp").read_text(encoding="utf-8"))
        self.assertEqual((result.checks_before, result.checks_after), (6, 6))
        # The Qt types left are reported for a person with their lines, not converted
        self.assertEqual(result.qt_left, [(44, ["QString", "QStringLiteral"])])
        self.assertEqual(result.qt_includes, [(24, "QtCore")])
        self.assertFalse(result.qt_free)

    def test_cmake_file_keeps_qt_but_not_qt_test_while_qt_is_left(self) -> None:
        cmake = (FIXTURES / "CMakeLists.txt.in").read_text(encoding="utf-8")
        self.assertEqual(port.convert_cmake(cmake, qt_left=True),
                         (FIXTURES / "CMakeLists.expected.txt").read_text(encoding="utf-8"))

    def test_cmake_file_without_qt_links_only_mne_libraries(self) -> None:
        cmake = (FIXTURES / "CMakeLists.txt.in").read_text(encoding="utf-8")
        converted = port.convert_cmake(cmake, qt_left=False, libraries=["mne_base"])
        self.assertEqual(converted, (FIXTURES / "CMakeLists.qt_free.expected.txt").read_text(encoding="utf-8"))
        self.assertNotIn("Qt", converted)
        self.assertNotIn("AUTOMOC", converted)


    def test_cmake_variants_lose_their_qt(self) -> None:
        cmake = ("set(CMAKE_AUTOMOC ON)\nfind_package(Qt6 REQUIRED COMPONENTS Core Test)\nset(SOURCES a.cpp)\n"
                 "qt_add_executable(${PROJECT_NAME} MANUAL_FINALIZATION ${SOURCES})\n"
                 "target_link_libraries(${PROJECT_NAME} PRIVATE ${QT_REQUIRED_COMPONENT_LIBS} mne_base Eigen3::Eigen)\n"
                 "target_link_libraries(${PROJECT_NAME} PRIVATE\n    Qt6::Core\n    Qt6::Test\n    mne_io\n    mne_viz_qt\n"
                 "    Eigen3::Eigen\n)\n"
                 "if(${QT_VERSION_MAJOR} GREATER_EQUAL 6)\n    qt_finalize_executable(${PROJECT_NAME})\nendif()\n"
                 "qt_finalize_target(${PROJECT_NAME})\n")
        self.assertEqual(port.convert_cmake(cmake, qt_left=False, libraries=["mne_io"]),
                         "set(SOURCES a.cpp)\nadd_executable(${PROJECT_NAME} ${SOURCES})\n"
                         "target_link_libraries(${PROJECT_NAME} PRIVATE mne_base Eigen3::Eigen)\n"
                         "target_link_libraries(${PROJECT_NAME} PRIVATE\n    mne_io\n    Eigen3::Eigen\n)\n")


    def test_qt_project_setup_and_a_target_named_by_hand(self) -> None:
        cmake = ("qt_standard_project_setup()\nadd_executable(test_a a.cpp)\n"
                 "target_link_libraries(test_a PRIVATE\n    mne_viz_qt\n    mne_io\n    Eigen3::Eigen\n)\n")
        self.assertEqual(port.convert_cmake(cmake, qt_left=False, libraries=["mne_core", "mne_io"]),
                         "add_executable(test_a a.cpp)\n"
                         "target_link_libraries(test_a PRIVATE\n    mne_core\n    mne_io\n    Eigen3::Eigen\n)\n")

    def test_qt_links_sharing_a_line_with_mne_libraries_leave_them_linked(self) -> None:
        cmake = ("target_link_libraries(${PROJECT_NAME} PRIVATE\n"
                 "    Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Test mne_utils\n"
                 "    ${QT_REQUIRED_COMPONENT_LIBS} mne_fiff Eigen3::Eigen\n)\n")
        # While Qt is left, only Qt Test goes; the library after it stays a library of its own
        self.assertEqual(port.convert_cmake(cmake, qt_left=True),
                         "target_link_libraries(${PROJECT_NAME} PRIVATE\n"
                         "    Qt${QT_VERSION_MAJOR}::Core mne_utils\n"
                         "    ${QT_REQUIRED_COMPONENT_LIBS} mne_fiff Eigen3::Eigen\n)\n")
        self.assertEqual(port.linked_libraries(port.convert_cmake(cmake, qt_left=True)), ["mne_utils", "mne_fiff"])
        # Without Qt the other items of those lines keep their indentation
        self.assertEqual(port.convert_cmake(cmake, qt_left=False, libraries=["mne_base"]),
                         "target_link_libraries(${PROJECT_NAME} PRIVATE\n"
                         "    mne_base\n"
                         "    mne_fiff Eigen3::Eigen\n)\n")

    def test_only_the_test_target_links_the_libraries_of_its_headers(self) -> None:
        cmake = ("project(test_a LANGUAGES CXX)\nadd_executable(${PROJECT_NAME} a.cpp)\n"
                 "target_link_libraries(${PROJECT_NAME} PRIVATE\n    Qt6::Core\n    mne_anonymize_ui\n    mne_io)\n"
                 "add_executable(fake_tool fake.cpp)\ntarget_link_libraries(fake_tool PRIVATE mne_base)\n")
        converted = port.convert_cmake(cmake, qt_left=False, libraries=["mne_base", "mne_viz"], known={"mne_base", "mne_io", "mne_viz"})
        # A target that is not a library of src/libs/mne (an application's UI library) stays; the helper's link is its own
        self.assertEqual(converted, "project(test_a LANGUAGES CXX)\nadd_executable(${PROJECT_NAME} a.cpp)\n"
                                    "target_link_libraries(${PROJECT_NAME} PRIVATE\n    mne_base\n    mne_viz\n    mne_anonymize_ui)\n"
                                    "add_executable(fake_tool fake.cpp)\ntarget_link_libraries(fake_tool PRIVATE mne_base)\n")
        # Libraries on the line of PRIVATE stay on it
        self.assertEqual(port.convert_cmake("target_link_libraries(${PROJECT_NAME} PRIVATE Qt6::Core mne_io mne_base)\n", qt_left=False,
                                            libraries=["mne_base", "mne_core"]),
                         "target_link_libraries(${PROJECT_NAME} PRIVATE mne_base mne_core)\n")

    def test_a_test_that_linked_qt_only_links_the_libraries_of_its_headers(self) -> None:
        cmake = "target_link_libraries(${PROJECT_NAME} PRIVATE ${QT_REQUIRED_COMPONENT_LIBS})\n"
        self.assertEqual(port.convert_cmake(cmake, qt_left=False, libraries=["mne_base"]),
                         "target_link_libraries(${PROJECT_NAME} PRIVATE\n    mne_base\n)\n")

    def test_find_package_over_several_lines_goes(self) -> None:
        cmake = "find_package(Qt${QT_VERSION_MAJOR} REQUIRED\n    COMPONENTS ${QT_REQUIRED_COMPONENTS}\n)\nset(SOURCES a.cpp)\n"
        self.assertEqual(port.convert_cmake(cmake, qt_left=False, libraries=["mne_base"]), "set(SOURCES a.cpp)\n")

    def test_library_lists_with_several_items_per_line(self) -> None:
        cmake = "set(MNE_LIBS_REQUIRED\n  mne_dsp mne_io\n    mne_math mne_viz_qt\n)\n"
        self.assertEqual(port.convert_cmake(cmake, qt_left=False, libraries=["mne_math"]),
                         "set(MNE_LIBS_REQUIRED\n  mne_math\n)\n")


class ConversionTests(unittest.TestCase):
    def test_slots_in_order_without_hooks_and_data_functions(self) -> None:
        result = port.convert_source(QT_FREE_TEST)
        self.assertIn("MNE_TEST_MAIN(TestHash, MNE_TEST_DATA(sizes))", result.text)
        self.assertIn("class TestHash\n{\npublic:\n", result.text)
        self.assertNotIn(".moc", result.text)
        self.assertTrue(result.qt_free)
        self.assertEqual(result.text.count('#include "../common/mne_test.h"'), 1)

    def test_moc_include_on_the_last_line_without_a_newline(self) -> None:
        result = port.convert_source(QT_FREE_TEST.rstrip("\n"))
        self.assertNotIn(".moc", result.text)
        self.assertTrue(result.qt_free)

    def test_messages_pass_std_string(self) -> None:
        self.assertEqual(port.as_std_string("qPrintable(name)"), "name.toStdString()")
        self.assertEqual(port.as_std_string(" qPrintable(a + b)"), " (a + b).toStdString()")
        self.assertEqual(port.as_std_string("path.toUtf8().constData()"), "path.toStdString()")
        self.assertEqual(port.as_std_string("info->name().toLatin1().data()"), "info->name().toStdString()")
        self.assertIsNone(port.as_std_string('"plain"'))
        converted = port.convert_source('void f() { QFAIL(qPrintable(error)); QSKIP(qUtf8Printable(why)); }\n').text
        self.assertIn("MNE_FAIL(error.toStdString())", converted)
        self.assertIn("MNE_SKIP(why.toStdString())", converted)

    def test_try_throws_benchmark_and_data_tag(self) -> None:
        result = port.convert_source(
            "void f() {\n"
            "    QTRY_COMPARE(a, 1);\n"
            "    QTRY_VERIFY_WITH_TIMEOUT(b, 100);\n"
            "    QVERIFY_THROWS_EXCEPTION(std::runtime_error, run());\n"
            "    QBENCHMARK {\n        run();\n    }\n"
            "    qDebug() << QTest::currentDataTag();\n"
            "}\n")
        for expected in ("MNE_TRY_COMPARE(a, 1)", "MNE_TRY_VERIFY_WITH_TIMEOUT(b, 100)",
                         "MNE_VERIFY_THROWS_EXCEPTION(std::runtime_error, run())", "    {\n        run();",
                         "mne::test::current_data_tag().c_str()"):
            self.assertIn(expected, result.text)
        self.assertEqual(result.notes, ["1 QBENCHMARK block(s) now run once"])
        self.assertEqual(result.qt_left, [(8, ["qDebug"])])
        # A file without the include of Qt Test (a helper header) gets no include
        self.assertNotIn("#include", result.text)
        self.assertEqual((result.checks_before, result.checks_after), (3, 3))

    def test_custom_main_with_qexec_runs_the_suite(self) -> None:
        text = QT_FREE_TEST.replace(
            "QTEST_GUILESS_MAIN(TestHash)\n",
            "int main(int argc, char* argv[])\n{\n    TestHash test;\n    return QTest::qExec(&test, argc, argv);\n}\n")
        converted = port.convert_source(text).text
        self.assertIn("    using MneTestSuite = TestHash;\n"
                      '    return mne::test::run<TestHash>("TestHash", {MNE_TEST_DATA(sizes)}, argc, argv);',
                      converted)
        self.assertNotIn("TestHash test;", converted)

    def test_tests_of_qt_user_interface_code_are_refused(self) -> None:
        text = QT_FREE_TEST.replace("QVERIFY(n > 0);", "QSignalSpy spy(&w, &W::done);\n        QTest::mouseClick(&w, Qt::LeftButton);")
        result = port.convert_source(text)
        self.assertEqual(result.text, text)
        self.assertEqual([what for _, what in result.refused], ["QSignalSpy", "QTest::mouseClick"])
        self.assertTrue(port.convert_source(text, allow_qt=True).text.startswith("#include"))
        self.assertIn("MNE_TEST_MAIN", port.convert_source(text, allow_qt=True).text)

    def test_unsupported_parts_are_reported(self) -> None:
        result = port.convert_source('void f() { QTest::ignoreMessage(QtWarningMsg, "x"); QEXPECT_FAIL("", "x", Abort); }\n')
        self.assertEqual([what for _, what in result.unsupported], ["QTest::ignoreMessage", "QEXPECT_FAIL"])

    def test_try_verify_with_a_message(self) -> None:
        text = 'void f() { QTRY_VERIFY2_WITH_TIMEOUT(ready(), qPrintable(log), 20000); QTRY_VERIFY2(done(), "x"); }\n'
        result = port.convert_source(text)
        self.assertIn("MNE_TRY_VERIFY2_WITH_TIMEOUT(ready(), log.toStdString(), 20000)", result.text)
        self.assertIn('MNE_TRY_VERIFY2(done(), "x")', result.text)
        self.assertEqual((result.checks_before, result.checks_after), (2, 2))

    def test_checks_are_counted_in_code_only(self) -> None:
        self.assertEqual(port.count_checks('QVERIFY(a); QCOMPARE(a, b); // QVERIFY(c)\n"QVERIFY(d)"; MNE_CHECK(e);'
                                           " QVERIFY2(f, g); QFETCH(int, h); QSKIP(\"x\");"), 4)


class DirectoryTests(unittest.TestCase):
    def make_repo(self, root: Path) -> Path:
        (root / "src/libs/mne/base").mkdir(parents=True)
        (root / "src/libs/mne/base/CMakeLists.txt").write_text(
            "project(mne_base)\nadd_library(${PROJECT_NAME} a.cpp)\n", encoding="utf-8")
        (root / "src/libs/mne/acq/fiff").mkdir(parents=True)
        (root / "src/libs/mne/acq/fiff/CMakeLists.txt").write_text(
            "project(mne_acq_fiff)\nadd_library(${PROJECT_NAME} a.cpp)\n", encoding="utf-8")
        (root / "src/libs/mne/acq/CMakeLists.txt").write_text(
            "project(mne_acq)\nadd_library(${PROJECT_NAME} a.cpp)\n", encoding="utf-8")
        for name in ("dsp", "io"):
            (root / "src/libs/mne" / name).mkdir(parents=True)
            (root / "src/libs/mne" / name / "CMakeLists.txt").write_text(
                f"project(mne_{name})\nadd_library(${{PROJECT_NAME}} a.cpp)\n", encoding="utf-8")
        test = root / "src/tests/test_hash"
        test.mkdir(parents=True)
        (test / "test_hash.cpp").write_text(QT_FREE_TEST, encoding="utf-8")
        (test / "CMakeLists.txt").write_text((FIXTURES / "CMakeLists.txt.in").read_text(encoding="utf-8"),
                                             encoding="utf-8")
        (root / "src/tests/CMakeLists.txt").write_text(TESTS_CMAKE, encoding="utf-8")
        return test

    def test_library_targets_and_included_libraries(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.make_repo(root)
            targets = port.library_targets(root)
            self.assertEqual(list(targets), ["acq/fiff", "acq", "base", "dsp", "io"])
            self.assertEqual(port.included_libraries(["#include <mne/acq/fiff/recorder.h>\n#include <mne/base/a.h>\n"
                                                      "#include <mne/acq/device.h>\n"], targets),
                             ["mne_acq", "mne_acq_fiff", "mne_base"])
            # The libraries the headers of a library include are linked too
            (root / "src/libs/mne/acq/device.h").write_text("#include <mne/base/a.h>\n", encoding="utf-8")
            self.assertEqual(port.included_libraries(["#include <mne/acq/device.h>\n"], targets, root),
                             ["mne_acq", "mne_base"])
            # A library built only with an optional dependency is never linked always (the Qt-free SDK lacks it)
            targets_with_onnx = {"ml/backends/onnx": "mne_ml_onnx", **targets}
            self.assertEqual(port.included_libraries(["#include <mne/ml/backends/onnx/onnx_backend.h>\n#include <mne/base/a.h>\n"],
                                                     targets_with_onnx), ["mne_base"])

    def test_a_qt_free_result_links_its_libraries_and_moves_out_of_the_qt_only_part(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            test = self.make_repo(root)
            code, report = port.port_directory(test, repo_root=root)
            self.assertEqual(code, 0)
            self.assertIn("src/tests/test_hash/CMakeLists.txt: Qt-free, links mne_base", report)
            # The libraries the CMake file linked before and no longer does are named for a person to check
            self.assertIn("src/tests/test_hash/CMakeLists.txt: no longer links mne_dsp mne_io (the test includes none "
                          "of their headers): check that it does not need them", report)
            cmake = (test / "CMakeLists.txt").read_text(encoding="utf-8")
            self.assertIn("set(MNE_LIBS_REQUIRED\n  mne_base\n)", cmake)
            self.assertNotIn("Qt", cmake)
            tests_cmake = (root / "src/tests/CMakeLists.txt").read_text(encoding="utf-8")
            self.assertEqual(tests_cmake, "add_subdirectory(test_mne_test)\n\n" + port.PORTED_MARKER
                             + "\nadd_subdirectory(test_hash)\n\n# The tests below are QtTest programs.\n"
                             "if(NOT MNE_BUILD_QT)\n  return()\nendif()\n\nadd_subdirectory(test_a)\n")
            # Converting again changes nothing
            before = (test / "test_hash.cpp").read_text(encoding="utf-8")
            port.port_directory(test, repo_root=root)
            self.assertEqual((test / "test_hash.cpp").read_text(encoding="utf-8"), before)

    def test_a_refused_directory_is_left_alone(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            test = self.make_repo(root)
            (test / "test_hash.cpp").write_text(QT_FREE_TEST.replace("QVERIFY(n > 0);", "QTest::qWait(10);"),
                                                encoding="utf-8")
            code, report = port.port_directory(test, repo_root=root)
            self.assertEqual(code, 1)
            self.assertIn("QTest::qWait", report[0])
            self.assertIn("QTEST_GUILESS_MAIN", (test / "test_hash.cpp").read_text(encoding="utf-8"))

    def test_a_conditional_registration_stays_for_a_person_to_move(self) -> None:
        tests_cmake = TESTS_CMAKE.replace("add_subdirectory(test_hash)\n", "if(BUILD_HASH)\n  add_subdirectory(test_hash)\nendif()\n")
        self.assertEqual(port.register_qt_free(tests_cmake, "test_hash"), tests_cmake)

    def test_registration_keeps_the_ported_block_sorted(self) -> None:
        once = port.register_qt_free(TESTS_CMAKE, "test_hash")
        twice = port.register_qt_free(once, "test_a")
        self.assertIn(port.PORTED_MARKER + "\nadd_subdirectory(test_a)\nadd_subdirectory(test_hash)\n\n", twice)
        self.assertEqual(port.register_qt_free(twice, "test_a"), twice)
        self.assertNotIn("endif()\n\nadd_subdirectory(test_a)", twice)


if __name__ == "__main__":
    unittest.main()
