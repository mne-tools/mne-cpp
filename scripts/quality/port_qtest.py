#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Convert the Qt Test parts of a test directory to the test framework of MNE-CPP (T26.2, D60).
"""Convert the Qt Test parts of one test directory to ``src/tests/common/mne_test.h`` (T26.2, D60).

The conversion is mechanical and only touches what Qt Test owns:

* the checks: ``QVERIFY``, ``QVERIFY2``, ``QCOMPARE``, ``QSKIP``, ``QFAIL``, ``QFETCH``, ``QTRY_VERIFY*`` (also ``QTRY_VERIFY2*``),
  ``QTRY_COMPARE*`` and ``QVERIFY_THROWS_EXCEPTION`` become their ``MNE_`` macros; a ``qPrintable(x)`` or
  ``x.toUtf8().constData()`` message of ``QVERIFY2``, ``QFAIL`` or ``QSKIP`` becomes ``x.toStdString()``;
* the data tables: ``QTest::addColumn``, ``QTest::newRow``, ``QTest::addRow``, ``QTest::currentDataTag()`` and
  ``QTest::currentTestFailed()`` become ``mne::test::add_column``, ``new_row``, ``add_row``,
  ``current_data_tag().c_str()`` and ``current_test_failed()``; ``QBENCHMARK`` blocks run once;
* the suite: the ``QObject`` base and ``Q_OBJECT`` go, ``private slots:`` becomes ``public:`` (order kept), and
  ``QTEST_GUILESS_MAIN``/``QTEST_APPLESS_MAIN`` (or a ``main`` calling ``QTest::qExec``) becomes ``MNE_TEST_MAIN``
  (``mne::test::run``) with ``MNE_TEST``/``MNE_TEST_DATA`` in the order of the slots, without ``initTestCase``,
  ``cleanupTestCase``, ``init``, ``cleanup`` and the ``*_data`` functions; ``#include "x.moc"`` goes;
* the includes: ``<QtTest>`` becomes ``"../common/mne_test.h"``; where other Qt remains, ``<QtCore>`` keeps it
  compiling until a person ports it;
* the CMake file: without Qt left, ``AUTOMOC``, the Qt packages and Qt links go and the test links the MNE-CPP
  libraries whose headers it includes; with Qt left, only Qt Test goes.

It does not port the Qt types a test uses for paths, files and strings (``QString``, ``QFile``, ``QDir``, ...): it
lists them with their line numbers for a person, who replaces them with the standard library and ``mne_base``
(``std::filesystem``, ``mne::TemporaryDirectory``, ``mne::executable_dir()``, ``string_utils``). It refuses tests
of Qt user-interface code (``QSignalSpy``, ``QTest::mouse*``, ``QTest::key*``, ``QTest::qWait*``, ``QTEST_MAIN``)
unless ``--allow-qt``. A test that is Qt-free after the conversion moves out of the Qt-only part of
``src/tests/CMakeLists.txt``, so it builds and runs in the Qt-free SDK.

Usage
-----
    python3 scripts/quality/port_qtest.py src/tests/test_base_sha256              # convert in place, report
    python3 scripts/quality/port_qtest.py src/tests/test_base_sha256 --dry-run    # report only
    python3 scripts/quality/port_qtest.py --count src/tests/test_base_*           # checks per file
"""

from __future__ import annotations

import argparse
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import include_sections  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[2]
SOURCE_SUFFIXES = {".cpp", ".h", ".hpp", ".cc", ".cxx"}
FRAMEWORK_INCLUDE = '#include "../common/mne_test.h"'
PORTED_MARKER = "# Tests ported from Qt Test to the test framework of MNE-CPP (TASK 26), also without Qt"
SPECIAL_FUNCTIONS = {"initTestCase", "cleanupTestCase", "init", "cleanup"}

# Longest names first, so QVERIFY2 is not read as QVERIFY
MACROS = [
    ("QVERIFY_THROWS_EXCEPTION", "MNE_VERIFY_THROWS_EXCEPTION"),
    ("QTRY_VERIFY2_WITH_TIMEOUT", "MNE_TRY_VERIFY2_WITH_TIMEOUT"),
    ("QTRY_VERIFY_WITH_TIMEOUT", "MNE_TRY_VERIFY_WITH_TIMEOUT"),
    ("QTRY_COMPARE_WITH_TIMEOUT", "MNE_TRY_COMPARE_WITH_TIMEOUT"),
    ("QTRY_VERIFY2", "MNE_TRY_VERIFY2"),
    ("QTRY_VERIFY", "MNE_TRY_VERIFY"),
    ("QTRY_COMPARE", "MNE_TRY_COMPARE"),
    ("QVERIFY2", "MNE_VERIFY2"),
    ("QVERIFY", "MNE_VERIFY"),
    ("QCOMPARE", "MNE_COMPARE"),
    ("QSKIP", "MNE_SKIP"),
    ("QFAIL", "MNE_FAIL"),
    ("QFETCH", "MNE_FETCH"),
]
CALLS = [
    (re.compile(r"\bQTest::addColumn\b"), "mne::test::add_column"),
    (re.compile(r"\bQTest::newRow\b"), "mne::test::new_row"),
    (re.compile(r"\bQTest::addRow\b"), "mne::test::add_row"),
    (re.compile(r"\bQTest::currentDataTag\s*\(\s*\)"), "mne::test::current_data_tag().c_str()"),
    (re.compile(r"\bQTest::currentTestFailed\b"), "mne::test::current_test_failed"),
]
_MACRO_RE = re.compile(r"\b(" + "|".join(name for name, _ in MACROS) + r")\b")
_BENCHMARK_RE = re.compile(r"\bQBENCHMARK(?:_ONCE)?\b[ \t]*")
_CHECK_RE = re.compile(r"\b(?:Q|MNE_)(?:VERIFY2?|COMPARE|TRY_VERIFY2?(?:_WITH_TIMEOUT)?|TRY_COMPARE(?:_WITH_TIMEOUT)?"
                       r"|VERIFY_THROWS_EXCEPTION)\s*\(|\bMNE_CHECK\s*\(")
# Tests of Qt user-interface code: events, signals and the event loop
_REFUSED_RE = re.compile(r"\bQSignalSpy\b|\bQTest::(?:mouse\w*|key\w*|qWait\w*|touchEvent|sendKeyEvent|simulateEvent)\b"
                         r"|\bQTEST_MAIN\b")
_UNSUPPORTED_RE = re.compile(r"\bQEXPECT_FAIL\b|\bQWARN\b|\bQFINDTESTDATA\b|\bQTest::(?:ignoreMessage|failOnWarning"
                             r"|currentTestFunction|toString|qSleep|setMainSourcePath|qExec)\b|\binitTestCase_data\b")
_QT_TEST_INCLUDE_RE = re.compile(
    r"^[ \t]*#[ \t]*include[ \t]*<(?:QtTest(?:/\w+(?:\.h)?)?|QTest|QSignalSpy)>[^\n]*\n", re.MULTILINE)
_QOBJECT_INCLUDE_RE = re.compile(r"^[ \t]*#[ \t]*include[ \t]*<(?:QtCore/)?QObject>[^\n]*\n", re.MULTILINE)
_MOC_INCLUDE_RE = re.compile(r"^[ \t]*#[ \t]*include[ \t]*\"(?:moc_)?[\w.]+\.(?:moc|cpp)\"[^\n]*(?:\n|\Z)", re.MULTILINE)
_QOBJECT_BASE_RE = re.compile(r"\b(class|struct)(\s+\w+)\s*:\s*public\s+QObject\b(\s*)")
_Q_OBJECT_LINE_RE = re.compile(r"^[ \t]*Q_OBJECT[ \t]*\n(?:[ \t]*\n)?", re.MULTILINE)
_SLOTS_RE = re.compile(r"\b(?:private|public|protected)\s+(?:slots|Q_SLOTS)\s*:")
_ACCESS_RE = re.compile(r"\b(private|public|protected)(\s+(?:slots|Q_SLOTS))?\s*:(?!:)")
_VOID_DECL_RE = re.compile(r"\bvoid\s+(\w+)\s*\(\s*(?:void)?\s*\)")
_MAIN_RE = re.compile(r"\bQTEST_(?:GUILESS_|APPLESS_)?MAIN\s*\(\s*(\w+)\s*\)[ \t]*;?")
_QEXEC_RE = re.compile(r"\bQTest::qExec\s*\(\s*&\s*(\w+)\s*(?:,\s*(\w+)\s*,\s*(\w+)\s*)?\)")
_MESSAGE_MACROS = ("MNE_VERIFY2", "MNE_TRY_VERIFY2", "MNE_TRY_VERIFY2_WITH_TIMEOUT", "MNE_FAIL", "MNE_SKIP")
_PRINTABLE_RE = re.compile(r"^\s*q(?:Utf8)?Printable\s*\((.*)\)\s*$", re.DOTALL)
_CONST_DATA_RE = re.compile(r"^\s*(.*?)\s*\.\s*to(?:Utf8|Latin1|Local8Bit)\s*\(\s*\)\s*\.\s*(?:constData|data)\s*\(\s*\)\s*$",
                            re.DOTALL)
_QT_TOKEN_RE = re.compile(
    r"\bQT?_[A-Z_]+\b|\bQt(?:Concurrent)?::\w+|\bQ[A-Z]+[a-z]\w*|\bq[A-Z]\w*(?=\s*[(<])|\bqApp\b"
    r"|\bq(?:u?int(?:8|16|32|64)?|real|sizetype|ptrdiff|u?intptr)\b|\bemit\b|\b(?:signals|slots)\s*:")
_QT_INCLUDE_RE = re.compile(r"^[ \t]*#[ \t]*include[ \t]*<(Q[^>]*)>", re.MULTILINE)
_MNE_INCLUDE_RE = re.compile(r"^[ \t]*#[ \t]*include[ \t]*<mne/([^>]+)>", re.MULTILINE)
_LOCAL_INCLUDE_RE = re.compile(r"^[ \t]*#[ \t]*include[ \t]*\"([^\"]+)\"", re.MULTILINE)
_STRING_COLUMN_RE = re.compile(r"\bmne::test::add_column\s*<\s*(Q\w+)\s*>")


def code_mask(text: str) -> str:
    """*text* with comments and the contents of string and character literals blanked, same length and lines."""
    out = list(text)
    i, n = 0, len(text)

    def blank(start: int, end: int) -> None:
        for k in range(start, min(end, n)):
            if out[k] != "\n":
                out[k] = " "

    while i < n:
        pair = text[i:i + 2]
        if pair == "//":
            end = text.find("\n", i)
            end = n if end < 0 else end
            blank(i, end)
            i = end
        elif pair == "/*":
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            blank(i, end)
            i = end
        elif text[i] == '"' and i > 0 and text[i - 1] == "R" and (i < 2 or not (text[i - 2].isalnum() or text[i - 2] == "_")):
            open_paren = text.find("(", i)
            closing = ")" + text[i + 1:open_paren] + '"'
            end = text.find(closing, open_paren)
            end = n if end < 0 else end + len(closing)
            blank(i + 1, end - 1)
            i = end
        elif text[i] in "\"'":
            if text[i] == "'" and i > 0 and text[i - 1].isalnum():
                i += 1  # digit separator
                continue
            quote, end = text[i], i + 1
            while end < n and text[end] != quote and text[end] != "\n":
                end += 2 if text[end] == "\\" else 1
            blank(i + 1, end)
            i = end + 1 if end < n and text[end] == quote else end
        else:
            i += 1
    return "".join(out)


def count_checks(text: str) -> int:
    """The checks of a test, in Qt Test's or the framework's spelling: VERIFY, VERIFY2, COMPARE, the TRY forms,
    VERIFY_THROWS_EXCEPTION and MNE_CHECK."""
    return len(_CHECK_RE.findall(code_mask(text)))


def _closing_paren(mask: str, open_index: int) -> int:
    depth = 0
    for k in range(open_index, len(mask)):
        if mask[k] in "([{":
            depth += 1
        elif mask[k] in ")]}":
            depth -= 1
            if depth == 0:
                return k
    return -1


def _split_arguments(mask: str, start: int, end: int) -> list[tuple[int, int]]:
    """Spans of the top-level arguments between *start* (after '(') and *end* (the ')')."""
    spans, depth, begin = [], 0, start
    for k in range(start, end):
        char = mask[k]
        if char in "([{":
            depth += 1
        elif char in ")]}":
            depth -= 1
        elif char == "," and depth == 0:
            spans.append((begin, k))
            begin = k + 1
    spans.append((begin, end))
    return spans


def _needs_parentheses(expression: str) -> bool:
    mask, depth = code_mask(expression), 0
    for k, char in enumerate(mask):
        if char in "([{":
            depth += 1
        elif char in ")]}":
            depth -= 1
        elif depth == 0 and (char.isspace() or char in "+*/%<=!&|?,^~") and mask[k:k + 2] != "->":
            return True
        elif depth == 0 and char == "-" and mask[k:k + 2] != "->":
            return True
    return False


def as_std_string(argument: str) -> str | None:
    """``x.toStdString()`` for a message ``qPrintable(x)`` or ``x.toUtf8().constData()``, else None."""
    for pattern in (_PRINTABLE_RE, _CONST_DATA_RE):
        match = pattern.match(argument)
        if match:
            inner = match.group(1).strip()
            leading = argument[:len(argument) - len(argument.lstrip())]
            return leading + (f"({inner})" if _needs_parentheses(inner) else inner) + ".toStdString()"
    return None


@dataclass
class Edit:
    start: int
    end: int
    text: str


def _apply(text: str, edits: list[Edit]) -> str:
    for edit in sorted(edits, key=lambda e: e.start, reverse=True):
        text = text[:edit.start] + edit.text + text[edit.end:]
    return text


@dataclass
class SourceResult:
    """The converted text of one source file and what a person still has to do."""

    text: str
    checks_before: int
    checks_after: int
    qt_left: list[tuple[int, list[str]]] = field(default_factory=list)
    qt_includes: list[tuple[int, str]] = field(default_factory=list)
    unsupported: list[tuple[int, str]] = field(default_factory=list)
    refused: list[tuple[int, str]] = field(default_factory=list)
    notes: list[str] = field(default_factory=list)

    @property
    def qt_free(self) -> bool:
        return not self.qt_left and not self.qt_includes


def _line_of(text: str, index: int) -> int:
    return text.count("\n", 0, index) + 1


def suite_functions(text: str, suite: str) -> list[str] | None:
    """The test functions of class *suite* in *text*, in the order of its slots, as MNE_TEST/MNE_TEST_DATA."""
    mask = code_mask(text)
    match = re.search(r"\b(?:class|struct)\s+" + re.escape(suite) + r"\b[^;{]*\{", mask)
    if not match:
        return None
    body_start = match.end()
    body_end = _closing_paren(mask, match.end() - 1)
    depth_at = [0] * (body_end - body_start)
    depth = 0
    for k in range(body_start, body_end):
        depth_at[k - body_start] = depth
        if mask[k] in "({":
            depth += 1
        elif mask[k] in ")}":
            depth -= 1
    events: list[tuple[int, str, str]] = []
    body = mask[body_start:body_end]
    for access in _ACCESS_RE.finditer(body):
        if depth_at[access.start()] == 0:
            events.append((access.start(), "access", "slots" if access.group(2) else "plain"))
    for declaration in _VOID_DECL_RE.finditer(body):
        if depth_at[declaration.start()] == 0:
            events.append((declaration.start(), "function", declaration.group(1)))
    in_slots, names = False, []
    for _, kind, value in sorted(events):
        if kind == "access":
            in_slots = value == "slots"
        elif in_slots and value not in names:
            names.append(value)
    entries = []
    for name in names:
        if name in SPECIAL_FUNCTIONS or name.endswith("_data"):
            continue
        entries.append(f"MNE_TEST_DATA({name})" if f"{name}_data" in names else f"MNE_TEST({name})")
    return entries


def _qt_tokens_by_line(text: str) -> tuple[list[tuple[int, list[str]]], list[tuple[int, str]]]:
    mask = code_mask(text)
    includes = [(_line_of(text, m.start()), m.group(1)) for m in _QT_INCLUDE_RE.finditer(text)]
    code = "".join("\n" if line.lstrip().startswith("#") and "include" in line else line + "\n"
                   for line in mask.split("\n"))
    by_line: dict[int, list[str]] = {}
    for match in _QT_TOKEN_RE.finditer(code):
        token = re.sub(r"\s+", "", match.group(0))
        tokens = by_line.setdefault(_line_of(code, match.start()), [])
        if token not in tokens:
            tokens.append(token)
    return sorted(by_line.items()), includes


def convert_source(text: str, suite_texts: dict[str, str] | None = None, allow_qt: bool = False) -> SourceResult:
    """Converts the Qt Test parts of one source file. *suite_texts* are the other sources of the directory, where
    the class named by ``QTEST_*_MAIN`` may be declared."""
    result = SourceResult(text=text, checks_before=count_checks(text), checks_after=0)
    mask = code_mask(text)
    for match in _REFUSED_RE.finditer(mask):
        result.refused.append((_line_of(text, match.start()), match.group(0)))
    if result.refused and not allow_qt:
        result.checks_after = result.checks_before
        return result

    edits: list[Edit] = []
    for match in _MACRO_RE.finditer(mask):
        edits.append(Edit(match.start(), match.end(), dict(MACROS)[match.group(1)]))
    for pattern, replacement in CALLS:
        for match in pattern.finditer(mask):
            edits.append(Edit(match.start(), match.end(), replacement))
    benchmarks = list(_BENCHMARK_RE.finditer(mask))
    for match in benchmarks:
        edits.append(Edit(match.start(), match.end(), ""))
    if benchmarks:
        result.notes.append(f"{len(benchmarks)} QBENCHMARK block(s) now run once")
    for match in _QOBJECT_BASE_RE.finditer(mask):
        edits.append(Edit(match.start(), match.end(), match.group(1) + match.group(2) + match.group(3)))
    for match in _SLOTS_RE.finditer(mask):
        edits.append(Edit(match.start(), match.end(), "public:"))
    for match in _Q_OBJECT_LINE_RE.finditer(mask):
        edits.append(Edit(match.start(), match.end(), ""))

    sources = {"": text, **(suite_texts or {})}

    def functions_of(suite: str) -> list[str] | None:
        for source in sources.values():
            found = suite_functions(source, suite)
            if found is not None:
                return found
        return None

    for match in _MAIN_RE.finditer(mask):
        suite = match.group(1)
        functions = functions_of(suite)
        if functions is None:
            result.unsupported.append((_line_of(text, match.start()), f"{match.group(0)}: class {suite} not found"))
            continue
        edits.append(Edit(match.start(), match.end(), f"MNE_TEST_MAIN({', '.join([suite, *functions])})"))
    for match in _QEXEC_RE.finditer(mask):
        variable = match.group(1)
        declaration = re.search(r"^([ \t]*)(\w+)\s+" + re.escape(variable) + r"\s*;[ \t]*\n", mask, re.MULTILINE)
        functions = functions_of(declaration.group(2)) if declaration else None
        if declaration is None or functions is None:
            result.unsupported.append((_line_of(text, match.start()), "QTest::qExec: suite class not found"))
            continue
        suite = declaration.group(2)
        arguments = f"{match.group(2)}, {match.group(3)}" if match.group(2) else "0, nullptr"
        line_start = mask.rfind("\n", 0, match.start()) + 1
        indent = re.match(r"[ \t]*", mask[line_start:]).group(0)
        edits.append(Edit(line_start, line_start, f"{indent}using MneTestSuite = {suite};\n"))
        edits.append(Edit(match.start(), match.end(),
                          f'mne::test::run<{suite}>("{suite}", {{{", ".join(functions)}}}, {arguments})'))
        uses = len(re.findall(r"\b" + re.escape(variable) + r"\b", mask))
        if uses == 2:
            edits.append(Edit(declaration.start(), declaration.end(), ""))
        else:
            result.notes.append(f"the suite object '{variable}' is used besides QTest::qExec; mne::test::run makes its own")
    for match in _UNSUPPORTED_RE.finditer(mask):
        if match.group(0) == "QTest::qExec":
            continue
        result.unsupported.append((_line_of(text, match.start()), match.group(0)))

    converted = _apply(text, edits)
    converted = _convert_messages(converted)
    converted = _MOC_INCLUDE_RE.sub(lambda m: "" if ".moc" in m.group(0) or "moc_" in m.group(0) else m.group(0),
                                    converted)
    qt_left, _ = _qt_tokens_by_line(_QT_TEST_INCLUDE_RE.sub("", converted))
    if not any("QObject" in tokens for _, tokens in qt_left):
        converted = _QOBJECT_INCLUDE_RE.sub("", converted)
    converted = _replace_test_include(converted, keep_qt_core=bool(qt_left))
    result.text = converted
    result.checks_after = count_checks(converted)
    result.qt_left, result.qt_includes = _qt_tokens_by_line(converted)
    for match in _STRING_COLUMN_RE.finditer(code_mask(converted)):
        result.notes.append(f"line {_line_of(converted, match.start())}: column of {match.group(1)}: a string column "
                            "must be std::string (string literals in rows become std::string)")
    return result


def _convert_messages(text: str) -> str:
    """``qPrintable(x)`` and ``x.toUtf8().constData()`` messages of the VERIFY2 forms, MNE_FAIL and MNE_SKIP pass
    ``x.toStdString()``."""
    mask = code_mask(text)
    edits: list[Edit] = []
    for match in re.finditer(r"\b(" + "|".join(_MESSAGE_MACROS) + r")\s*\(", mask):
        open_index = match.end() - 1
        close = _closing_paren(mask, open_index)
        if close < 0:
            continue
        spans = _split_arguments(mask, open_index + 1, close)
        # The message: the second argument of the VERIFY2 forms, the first of FAIL and SKIP
        expected = {"MNE_VERIFY2": 2, "MNE_TRY_VERIFY2": 2, "MNE_TRY_VERIFY2_WITH_TIMEOUT": 3}.get(match.group(1))
        if expected is not None and len(spans) != expected:
            continue
        start, end = spans[1] if expected is not None else spans[0]
        replaced = as_std_string(text[start:end])
        if replaced is not None:
            edits.append(Edit(start, end, replaced))
    return _apply(text, edits)


def _replace_test_include(text: str, keep_qt_core: bool) -> str:
    """``<QtTest>`` becomes the framework's include, in the INCLUDES section; ``<QtCore>`` where Qt is left."""
    if not _QT_TEST_INCLUDE_RE.search(text):
        return text
    text = _QT_TEST_INCLUDE_RE.sub("", text)
    added = [FRAMEWORK_INCLUDE] if FRAMEWORK_INCLUDE not in text else []
    if keep_qt_core and not re.search(r"^[ \t]*#[ \t]*include[ \t]*<QtCore>", text, re.MULTILINE):
        added.append("#include <QtCore>")
    if not added:
        return text
    lines = text.split("\n")
    block = include_sections.find_block(lines)
    if block is not None:
        first = block.items[0].first_line - 1 - (len(block.items[0].lines) - 1)
        lines[first:first] = added
        text = "\n".join(lines)
        fixed = include_sections.fix(text)
        return fixed if fixed is not None else text
    first_include = re.search(r"^[ \t]*#[ \t]*include\b", text, re.MULTILINE)
    position = first_include.start() if first_include else 0
    return text[:position] + "\n".join(added) + "\n" + text[position:]


# ---------------------------------------------------------------------------------------------------------------------
# CMake
# ---------------------------------------------------------------------------------------------------------------------

# Built only when their dependency is found (ONNX Runtime, SDL, Qt): a Qt-free SDK without them must still link the test
OPTIONAL_LIBRARIES = frozenset({"mne_ml_onnx", "mne_viz_sdl", "mne_viz_qt"})


def library_targets(repo_root: Path = REPO_ROOT) -> dict[str, str]:
    """Include prefix (``io``, ``acq/fiff``, ``viz/backends/qt``) to CMake target, deepest first."""
    base = repo_root / "src/libs/mne"
    targets: dict[str, str] = {}
    for cmake in base.rglob("CMakeLists.txt"):
        text = cmake.read_text(encoding="utf-8", errors="replace")
        project = re.search(r"^\s*project\s*\(\s*(\w+)", text, re.MULTILINE)
        if project and re.search(r"\badd_library\s*\(\s*\$\{PROJECT_NAME\}", text):
            targets[cmake.parent.relative_to(base).as_posix()] = project.group(1)
    return dict(sorted(targets.items(), key=lambda item: (-item[0].count("/"), item[0])))


def included_libraries(texts: list[str], targets: dict[str, str], repo_root: Path | None = None) -> list[str]:
    """The MNE-CPP libraries whose headers *texts* include (deepest include prefix wins). With *repo_root*, also the
    libraries the headers of those libraries include, since a header's types need their library at link time."""
    def libraries_of(text: str) -> list[str]:
        found = []
        for include in _MNE_INCLUDE_RE.findall(text):
            target = next((t for prefix, t in targets.items() if include.startswith(prefix + "/")), None)
            if target and target not in found:
                found.append(target)
        return found

    found: list[str] = []
    for text in texts:
        found += [target for target in libraries_of(text) if target not in found]
    if repo_root is not None:
        roots = {target: prefix for prefix, target in targets.items()}
        pending = list(found)
        while pending:
            prefix = roots[pending.pop()]
            directory = repo_root / "src/libs/mne" / prefix
            nested = [other for other in targets if other != prefix and other.startswith(prefix + "/")]
            for header in directory.rglob("*.h"):
                relative = header.relative_to(repo_root / "src/libs/mne").as_posix()
                if any(relative.startswith(other + "/") for other in nested):
                    continue
                for target in libraries_of(header.read_text(encoding="utf-8", errors="replace")):
                    if target not in found:
                        found.append(target)
                        pending.append(target)
    # Libraries built only with an optional dependency are linked by the test under if(TARGET ...), never always
    return sorted(target for target in found if target not in OPTIONAL_LIBRARIES)


_CMAKE_DROP_LINE = re.compile(
    r"^\s*(?:#\s*Handle qt uic.*|qt_standard_project_setup\s*\(\s*\)|set\s*\(\s*CMAKE_AUTO(?:UIC|MOC|RCC)\s+ON\s*\)|set\s*\(\s*QT_REQUIRED_COMPONENTS\b.*\)"
    r"|find_package\s*\(\s*QT\b.*\)|find_package\s*\(\s*Qt(?:6|5|\$\{QT_VERSION_MAJOR\})\b.*\)"
    r"|set\s*\(\s*QT_REQUIRED_COMPONENT_LIBS\b.*\)|list\s*\(\s*TRANSFORM\s+QT_REQUIRED_COMPONENT_LIBS\b.*\))\s*$",
    re.IGNORECASE)
_CMAKE_QT_EXECUTABLE = re.compile(
    r"^[ \t]*if\s*\(\s*\$\{QT_VERSION_MAJOR\}\s+GREATER_EQUAL\s+6\s*\)\s*\n\s*qt_add_executable\s*\(\s*([^)\s]+)"
    r"\s+MANUAL_FINALIZATION\s+([^)]*)\)\s*\n\s*else\s*\(\s*\)\s*\n\s*add_executable\s*\([^)]*\)\s*\n\s*endif\s*\(\s*\)",
    re.MULTILINE | re.IGNORECASE)
_CMAKE_QT_ADD_EXECUTABLE = re.compile(r"\bqt_add_executable\s*\(\s*([^)\s]+)\s+(?:MANUAL_FINALIZATION\s+)?([^)]*)\)",
                                      re.IGNORECASE)
_CMAKE_FINALIZE = re.compile(
    r"^[ \t]*if\s*\([^)\n]*QT_VERSION_MAJOR[^)\n]*\)\s*\n\s*qt_finalize_(?:executable|target)\s*\([^)]*\)\s*\n"
    r"\s*endif\s*\(\s*\)[ \t]*\n|^[ \t]*qt_finalize_(?:executable|target)\s*\([^)]*\)[ \t]*\n", re.MULTILINE | re.IGNORECASE)
_CMAKE_QT_LINK = re.compile(r"(?:\$\{QT_REQUIRED_COMPONENT_LIBS\}|\bQt(?:6|5|\$\{QT_VERSION_MAJOR\})::\w+)")
_CMAKE_QT_TEST_LINK = re.compile(r"\bQt(?:6|5|\$\{QT_VERSION_MAJOR\})::Test\b")


def _drop_qt_links(text: str, link: re.Pattern[str]) -> str:
    """Removes the Qt links *link* matches; the other items of their lines stay, separated and indented as before, and
    a line left empty goes."""
    lines: list[str] = []
    for line in text.split("\n"):
        if not link.search(line):
            lines.append(line)
            continue
        indent = re.match(r"[ \t]*", line).group(0)
        rest = link.sub(" ", line[len(indent):])
        items = rest.split()
        if not items:
            continue
        lines.append(indent + " ".join(items))
    return "\n".join(lines)
_CMAKE_MNE_LIBS = re.compile(r"(set\s*\(\s*MNE_LIBS_REQUIRED\b)([^)]*)\)", re.IGNORECASE)


_CMAKE_LINK_CALL = re.compile(r"(target_link_libraries\s*\(\s*(?:\$\{PROJECT_NAME\}|\w+)\s+PRIVATE\b)([^)]*)\)", re.IGNORECASE)
_CMAKE_MNE_ITEM = re.compile(r"^[ \t]*mne_\w+(?:[ \t]+mne_\w+)*[ \t]*$")


def _set_libraries(text: str, libraries: list[str] | None, known: set[str] | None = None) -> str:
    """The MNE-CPP libraries of the test (MNE_LIBS_REQUIRED, else the mne_* items of the test target's
    target_link_libraries) become *libraries*; without *libraries* only mne_viz_qt goes. With *known* (the library
    targets of src/libs/mne), other mne_* targets, e.g. an application's UI library, stay. The link calls of other
    targets of the file are left alone."""
    project = re.search(r"^\s*project\s*\(\s*(\w+)", text, re.MULTILINE)

    def replace(match: re.Match[str]) -> str:
        if not match.group(1).startswith("set"):
            target = re.match(r"target_link_libraries\s*\(\s*(\S+)", match.group(1), re.IGNORECASE).group(1)
            if project is not None and target not in ("${PROJECT_NAME}", project.group(1)):
                return match.group(0)
        items = match.group(2).split("\n")
        if libraries is None:
            kept = [re.sub(r"[ \t]*\bmne_viz_qt\b", "", item) if _CMAKE_MNE_ITEM.match(item) else item for item in items]
            return match.group(1) + "\n".join(item for item in kept if item.strip() or item == kept[0]) + ")"
        first = next((k for k, item in enumerate(items) if _CMAKE_MNE_ITEM.match(item)), None)
        if first is None:
            if any(item.strip() for item in items):
                return match.group(0)
            # The call linked Qt only: it links the libraries now
            return match.group(1) + "\n" + "".join(f"    {name}\n" for name in libraries) + ")"
        others = [name for item in items if _CMAKE_MNE_ITEM.match(item) for name in item.split()
                  if known is not None and name not in known and name not in libraries and name not in OPTIONAL_LIBRARIES]
        names = list(libraries) + others
        if first == 0 and len(items) == 1:
            return match.group(1) + " " + " ".join(names) + ")"
        indent = re.match(r"[ \t]*", items[first]).group(0) if first > 0 else "    "
        kept = [item for item in items if not _CMAKE_MNE_ITEM.match(item)]
        position = sum(1 for item in items[:first] if not _CMAKE_MNE_ITEM.match(item))
        kept[position:position] = [f"{indent}{name}" for name in names]
        return match.group(1) + "\n".join(kept) + ")"

    if _CMAKE_MNE_LIBS.search(text):
        return _CMAKE_MNE_LIBS.sub(replace, text)
    return _CMAKE_LINK_CALL.sub(replace, text)


def linked_libraries(text: str) -> list[str]:
    """The MNE-CPP libraries a CMake file links (target_link_libraries and MNE_LIBS_REQUIRED), in order."""
    found: list[str] = []
    for match in list(_CMAKE_LINK_CALL.finditer(text)) + list(_CMAKE_MNE_LIBS.finditer(text)):
        found += [name for name in re.findall(r"\bmne_\w+", match.group(2)) if name not in found]
    return found


def convert_cmake(text: str, qt_left: bool, libraries: list[str] | None = None, known: set[str] | None = None) -> str:
    """The CMake file of a converted test: without Qt Test; without any Qt and with *libraries* as its MNE-CPP
    libraries when no Qt is left."""
    if qt_left:
        text = re.sub(r"(QT_REQUIRED_COMPONENTS[^)\n]*?)[ \t]+Test\b", r"\1", text)
        text = re.sub(r"(find_package\s*\(\s*Qt\w*\s[^)]*COMPONENTS[^)]*?)[ \t]+Test\b", r"\1", text)
        return _drop_qt_links(text, _CMAKE_QT_TEST_LINK)
    text = _CMAKE_QT_EXECUTABLE.sub(lambda m: f"add_executable({m.group(1)} {m.group(2).strip()})", text)
    text = _CMAKE_QT_ADD_EXECUTABLE.sub(lambda m: f"add_executable({m.group(1)} {m.group(2).strip()})", text)
    text = _CMAKE_FINALIZE.sub("", text)
    # find_package of Qt over several lines
    text = re.sub(r"^[ \t]*find_package\s*\(\s*(?:QT|Qt(?:6|5|\$\{QT_VERSION_MAJOR\}))(?=[\s)])[^)]*\)[ \t]*\n", "", text, flags=re.MULTILINE)
    text = "".join(line for line in text.splitlines(keepends=True) if not _CMAKE_DROP_LINE.match(line))
    text = _drop_qt_links(text, _CMAKE_QT_LINK)
    text = _set_libraries(text, libraries, known)
    # Lines emptied by the removals: at most one empty line in a row, none inside a call
    text = re.sub(r"\(\s*\n(?:[ \t]*\n)+", "(\n", text)
    text = re.sub(r"\n(?:[ \t]*\n){2,}", "\n\n", text)
    return text


def register_qt_free(tests_cmake: str, name: str) -> str:
    """Moves ``add_subdirectory(name)`` out of the Qt-only part of src/tests/CMakeLists.txt into the block of
    ported tests (sorted), creating the block before the Qt-only part when there is none."""
    line_re = re.compile(r"^[ \t]*add_subdirectory\(\s*" + re.escape(name) + r"\s*\)[ \t]*\n", re.MULTILINE)
    guard = re.search(r"^if\s*\(\s*NOT\s+MNE_BUILD_QT\s*\)", tests_cmake, re.MULTILINE)
    if guard is None:
        return tests_cmake
    current = line_re.search(tests_cmake)
    if current is not None and current.start() < guard.start():
        return tests_cmake
    if current is not None and re.match(r"[ \t]+", current.group(0)):
        # Registered inside an if() block (an optional tool or library): a person moves the block
        return tests_cmake
    if current is not None:
        tests_cmake = tests_cmake[:current.start()] + tests_cmake[current.end():]
    marker = tests_cmake.find(PORTED_MARKER)
    if marker < 0:
        # Before the comment block that introduces the Qt-only part
        guard = re.search(r"^if\s*\(\s*NOT\s+MNE_BUILD_QT\s*\)", tests_cmake, re.MULTILINE)
        start = guard.start()
        while True:
            previous = tests_cmake.rfind("\n", 0, start - 1) + 1
            if previous < start and tests_cmake[previous:start].lstrip().startswith("#"):
                start = previous
            else:
                break
        block = f"{PORTED_MARKER}\nadd_subdirectory({name})\n\n"
        return tests_cmake[:start] + block + tests_cmake[start:]
    block_start = tests_cmake.index("\n", marker) + 1
    block_end = tests_cmake.find("\n\n", block_start)
    block_end = len(tests_cmake) if block_end < 0 else block_end + 1
    entries = [line for line in tests_cmake[block_start:block_end].splitlines() if line.strip()]
    entries = sorted(set(entries + [f"add_subdirectory({name})"]))
    return tests_cmake[:block_start] + "\n".join(entries) + "\n" + tests_cmake[block_end:]


# ---------------------------------------------------------------------------------------------------------------------
# Directory
# ---------------------------------------------------------------------------------------------------------------------

def local_headers(directory: Path, texts: list[str]) -> list[str]:
    """Texts of the headers next to the test (and in src/tests/common) that its sources include."""
    found: list[str] = []
    seen: set[Path] = set()
    pending = list(texts)
    while pending:
        text = pending.pop()
        for include in _LOCAL_INCLUDE_RE.findall(text):
            path = (directory / include).resolve()
            if path in seen or not path.is_file() or path.suffix not in SOURCE_SUFFIXES:
                continue
            seen.add(path)
            content = path.read_text(encoding="utf-8", errors="replace")
            found.append(content)
            pending.append(content)
    return found


def port_directory(directory: Path, allow_qt: bool = False, write: bool = True,
                   repo_root: Path = REPO_ROOT) -> tuple[int, list[str]]:
    """Converts one test directory; returns the exit code and the report lines."""
    sources = sorted(p for p in directory.iterdir() if p.is_file() and p.suffix in SOURCE_SUFFIXES)
    texts = {p: p.read_text(encoding="utf-8") for p in sources}
    report: list[str] = []
    results: dict[Path, SourceResult] = {}
    for path, text in texts.items():
        others = {o.name: t for o, t in texts.items() if o != path}
        results[path] = convert_source(text, others, allow_qt)
    refused = [(p, r) for p, r in results.items() if r.refused and not allow_qt]
    if refused:
        for path, result in refused:
            for line, what in result.refused:
                report.append(f"{_rel(path, repo_root)}:{line}: {what}: a test of Qt user-interface code "
                              "(convert with --allow-qt; it keeps Qt for what it tests)")
        return 1, report
    qt_left = False
    for path, result in results.items():
        name = _rel(path, repo_root)
        changed = result.text != texts[path]
        report.append(f"{name}: {'converted' if changed else 'unchanged'}, checks {result.checks_before} -> "
                      f"{result.checks_after}")
        for line, what in result.unsupported:
            report.append(f"  {line}: {what}: not converted, port by hand")
        for note in result.notes:
            report.append(f"  note: {note}")
        if result.qt_includes:
            report.append("  Qt includes left: " + ", ".join(f"{line}: <{what}>" for line, what in result.qt_includes))
        if result.qt_left:
            report.append("  Qt left (replace with std and mne_base):")
            report += [f"    {line}: {', '.join(tokens)}" for line, tokens in result.qt_left]
        qt_left = qt_left or not result.qt_free or bool(result.unsupported)
        if write and changed:
            path.write_text(result.text, encoding="utf-8")
    cmake_path = directory / "CMakeLists.txt"
    if cmake_path.is_file():
        cmake = cmake_path.read_text(encoding="utf-8")
        converted_texts = [r.text for r in results.values()]
        libraries = None
        targets = library_targets(repo_root)
        if not qt_left:
            all_texts = converted_texts + local_headers(directory, converted_texts)
            libraries = included_libraries(all_texts, targets, repo_root) or None
        new_cmake = convert_cmake(cmake, qt_left, libraries, set(targets.values()))
        dropped = sorted(set(linked_libraries(cmake)) - set(linked_libraries(new_cmake)) - {"mne_viz_qt"})
        if dropped:
            report.append(f"{_rel(cmake_path, repo_root)}: no longer links {' '.join(dropped)} (the test includes none of "
                          "their headers): check that it does not need them")
        if not qt_left and re.search(r"\bQT_|\bQt\w*::|\bqt_\w+\s*\(|AUTOMOC|mne_viz_qt", new_cmake):
            report.append(f"{_rel(cmake_path, repo_root)}: Qt left in the CMake file, remove it by hand")
        report.append(f"{_rel(cmake_path, repo_root)}: "
                      + ("Qt Test removed, Qt kept for the types left" if qt_left
                         else "Qt-free" + (f", links {' '.join(libraries)}" if libraries else "")))
        if write and new_cmake != cmake:
            cmake_path.write_text(new_cmake, encoding="utf-8")
    tests_cmake = directory.parent / "CMakeLists.txt"
    if not qt_left and tests_cmake.is_file():
        old = tests_cmake.read_text(encoding="utf-8")
        new = register_qt_free(old, directory.name)
        if new != old:
            report.append(f"{_rel(tests_cmake, repo_root)}: {directory.name} registered outside the Qt-only part")
            if write:
                tests_cmake.write_text(new, encoding="utf-8")
        elif re.search(r"^[ \t]+add_subdirectory\(\s*" + re.escape(directory.name) + r"\s*\)", old, re.MULTILINE):
            report.append(f"{_rel(tests_cmake, repo_root)}: {directory.name} is registered inside an if() block of the Qt-only part: "
                          "move the block by hand")
    return 0, report


def _rel(path: Path, root: Path) -> str:
    try:
        return path.resolve().relative_to(root.resolve()).as_posix()
    except ValueError:
        return path.as_posix()


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("directories", nargs="+", type=Path, help="test directories (src/tests/test_*)")
    parser.add_argument("--allow-qt", action="store_true",
                        help="also convert tests of Qt user-interface code (QSignalSpy, QTest::mouse*, ...)")
    parser.add_argument("--dry-run", action="store_true", help="report only, write nothing")
    parser.add_argument("--count", action="store_true", help="print the checks per source file and exit")
    args = parser.parse_args(argv)
    if args.count:
        for directory in args.directories:
            for path in sorted(p for p in directory.rglob("*") if p.suffix in SOURCE_SUFFIXES):
                print(f"{_rel(path, REPO_ROOT)}: {count_checks(path.read_text(encoding='utf-8', errors='replace'))}")
        return 0
    status = 0
    for directory in args.directories:
        if not directory.is_dir():
            print(f"error: {directory} is not a directory", file=sys.stderr)
            return 2
        code, report = port_directory(directory, args.allow_qt, not args.dry_run)
        print("\n".join(report))
        status = max(status, code)
    return status


if __name__ == "__main__":
    raise SystemExit(main())
