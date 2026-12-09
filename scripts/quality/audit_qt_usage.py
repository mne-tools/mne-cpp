#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Count Qt usage per library, command-line tool, application and example so it can only fall (gate G13).
"""Qt usage per library, command-line tool, application and example for gate G13.

For every library under ``src/libs/mne`` (a directory whose CMakeLists.txt calls ``add_library``; nested
libraries such as ``acq/fiff`` count separately) it reports:

* ``tokens``                  Qt identifiers in code, by category (comments, strings and ``#include`` lines removed)
* ``public_header_includes``  ``#include <Q...>`` in public headers (``detail/`` and ``*_p.h`` are private)
* ``q_object``                ``Q_OBJECT`` classes
* ``modules``                 Qt modules the library's CMakeLists.txt requests

The policy keeps a ceiling per library and metric; CI fails when one is exceeded, so Qt use may only fall and a
library that has become Qt-free stays Qt-free. Uses Qt keeps by design (D16) are listed with their reason.

Command-line tools (``src/tools/<group>/<tool>``) and applications (``src/apps/<app>``, and each plugin of a ``split``
plugin directory on its own) are reported as units (T10.8) with the same token categories and
the Qt modules of their CMakeLists.txt files, plus the source files that use Qt split into

* ``ui_files``      files that include a Qt Widgets, Gui, OpenGL or Svg header, use such a class, have a Qt Designer
                    form (``ui_*.h`` or a ``.ui`` file of the same name) or host a ``viz_qt`` class; a header and the
                    source of the same name share the verdict, as they are one class
* ``non_ui_files``  every other file with a Qt token or a Qt include (models, I/O, threads, settings, processing)

with ``non_ui_tokens`` (the Qt tokens of the non-UI files) and ``ui_replaceable_tokens`` (tokens of the
std-replaceable categories, files, containers, threads, ..., inside UI files, i.e. non-UI Qt in a file that also
hosts a window). Their ceilings hold ``tokens``, ``non_ui_tokens`` and ``non_ui_files`` (and the categories and
modules); a Qt-free tool or application stays Qt-free.

Examples (``src/examples/<example>``, T10.11) are units too, and their scope is Qt-free as a whole (``"qt_free": true``
in the policy): every example, a new one included, has no Qt token, no Qt include and no Qt module. Window examples
choose their backend through a host factory, one source file per backend; the Qt one names ``viz::qt`` and nothing of
Qt, and is listed in ``backend_host_files`` so it does not count as Qt code.

Usage
-----
    python3 scripts/quality/audit_qt_usage.py --markdown /dev/stdout
    python3 scripts/quality/audit_qt_usage.py --ceilings
    python3 scripts/quality/audit_qt_usage.py --print-ceilings tools
    python3 scripts/quality/audit_qt_usage.py --print-ceilings examples
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parent))
from audit_maintainability import strip_comments_and_strings  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[2]
POLICY_FILE = Path(__file__).resolve().parent / "qt_usage_policy.json"
EXTENSIONS = {".h", ".hpp", ".cpp", ".cc", ".cxx"}
UNIT_SCOPES = ("tools", "applications", "examples")
# Categories the standard library or MNE-CPP's foundation replaces, so they are not user-interface code even in a
# UI file (G13: a tool links Qt only for the window it opens).
REPLACEABLE = ("containers", "files", "json", "network", "random", "regex", "smart_pointers", "threads")

_TOKEN = re.compile(
    r"\bQT?_[A-Z_]+\b|\bQ(?:FAIL|SKIP|VERIFY2?|COMPARE|TRY_\w+)\b|\bQt(?:Concurrent)?::\w+|\bQ[A-Z]+[a-z]\w*"
    r"|\bq[A-Z]\w*"
    r"|\bq(?:u?int(?:8|16|32|64)?|real|sizetype|ptrdiff|u?intptr)\b|\bemit\b|\b(?:signals|slots)\s*:")
_INCLUDE = re.compile(r"^\s*#\s*include\s*<(Q\w*)", re.MULTILINE)
_INCLUDE_LINE = re.compile(r"^\s*#\s*include\b.*$", re.MULTILINE)
_MODULES = re.compile(r"QT_REQUIRED_COMPONENTS\s+([^)$]*)\)|Qt(?:\$\{QT_VERSION_MAJOR\}|6|5)::(\w+)")

# First match wins; the categories follow the replaced/kept split of G13.
CATEGORIES: list[tuple[str, re.Pattern[str]]] = [(name, re.compile(pattern)) for name, pattern in [
    ("objects_signals", r"^(?:Q_OBJECT|Q_GADGET|Q_SIGNALS|Q_SLOTS|Q_INVOKABLE|Q_PROPERTY|Q_ENUMS?|Q_DECLARE_METATYPE"
                        r"|QObject|QMetaObject|QMetaType|QVariant\w*|QEvent|QCoreApplication|QPointer|emit"
                        r"|signals\s*:|slots\s*:)$"),
    ("logging", r"^(?:q(?:Debug|Info|Warning|Critical|Fatal|InstallMessageHandler)|QDebug|QMessageLog\w*|QtMsgType)$"),
    ("strings", r"^(?:QString\w*|QChar|QByteArray\w*|QLatin1\w*|QStringLiteral|QUtf8StringView|QAnyStringView)$"),
    ("containers", r"^(?:QList|QVector|QMap|QMultiMap|QHash|QMultiHash|QSet|QPair|QQueue|QStack|QVarLengthArray"
                   r"|QSpan)$"),
    ("smart_pointers", r"^(?:QSharedPointer|QScopedPointer|QScopedArrayPointer|QWeakPointer|QSharedData\w*"
                       r"|QExplicitlySharedDataPointer|QEnableSharedFromThis)$"),
    ("files", r"^(?:QFile\w*|QDir\w*|QDataStream|QTextStream|QIODevice\w*|QSaveFile|QTemporary\w+|QStandardPaths"
              r"|QBuffer|QSettings|QResource|QLibrary|QProcess\w*)$"),
    ("threads", r"^(?:QThread\w*|QMutex\w*|QRecursiveMutex|QReadWriteLock|QReadLocker|QWriteLocker"
                r"|QWaitCondition|QAtomic\w+|QSemaphore\w*|QRunnable|QFuture\w*|QPromise|QtConcurrent::\w+)$"),
    ("random", r"^QRandomGenerator\w*$"),
    ("time", r"^(?:QDateTime|QDate|QTime|QElapsedTimer|QTimer|QDeadlineTimer|QTimeZone|QChronoTimer)$"),
    ("gui", r"^(?:QVector[234]D|QMatrix[234]x[234]|QMatrix4x4|QQuaternion|QColor|QImage|QPixmap|QFont\w*|QPainter\w*"
            r"|QPen|QBrush|QPolygonF?|QTransform|QGuiApplication|QOpenGL\w*|QRhi\w*|QWidget|QIcon)$"),
    ("json", r"^(?:QJson\w*|QCbor\w*)$"),
    ("network", r"^(?:QTcp\w*|QUdp\w*|QHostAddress|QHostInfo|QAbstractSocket|QNetwork\w*|QLocal(?:Socket|Server)"
                r"|QSsl\w*)$"),
    ("regex", r"^(?:QRegularExpression\w*|QRegExp)$"),
    ("global", r"^(?:QT?_[A-Z_]+|Qt::\w+|q[A-Z]\w*|qu?int\d*|qreal|qsizetype|qptrdiff|qu?intptr)$"),
]]


def category(token: str) -> str:
    for name, pattern in CATEGORIES:
        if pattern.match(token):
            return name
    return "other"


# Classes of Qt Widgets, Gui, OpenGL and Svg by name, since the report must not depend on a Qt install. Qt Core
# classes with similar names (QCoreApplication, QStringView, QTextStream, QStaticPlugin, QMimeData, the model base
# classes and QRect/QSize/QPoint) do not match.
_UI_MODULE = re.compile(r"^Qt(?:Widgets|Gui|OpenGL\w*|Svg\w*|PrintSupport)$")
_UI_CLASS = re.compile(
    r"^Q(?:\w*Widget\w*|\w*Layout|\w*Dialog\w*|\w*Button|\w*ButtonGroup|\w*Box|\w*Bar|\w*Edit|\w*Menu\w*|\w*Slider"
    r"|Dial|\w*Label|\w*Frame|Splitter\w*|\w*Area|\w*Delegate|\w*Window|\w*Item|Action\w*|\w*Gesture\w*"
    r"|(?:Table|Tree|List|Graphics|Header|Column|AbstractItem|Undo)View|Graphics\w+|Svg\w*|Style\w*"
    r"|Text(?!Stream|Codec|BoundaryFinder|Decoder|Encoder)\w+|StaticText|Palette|Cursor|Screen|Region|Bitmap|Picture"
    r"|Movie|Image\w*|Pixmap\w*|Paint\w*|\w*Gradient|Color\w*|Icon\w*|Font\w*|Pen|Brush|Polygon\w*|Transform"
    r"|KeySequence|(?:Mouse|Wheel|Close|Resize|Hover|Enter|Drop|Drag\w*|ContextMenu|Key|Focus|Show|Hide|Move|Input"
    r"|Tablet|Touch|NativeGesture|Expose|Shortcut|Help|StatusTip|WhatsThisClicked|Icon|FileOpen|Scroll\w*"
    r"|PlatformSurface)Event|Application|GuiApplication|Desktop\w*|Clipboard|Shortcut|Scroller\w*|Splash\w*"
    r"|Progress\w*|SizePolicy|Completer|SystemTrayIcon|\w*Validator|ToolTip|WhatsThis|StandardItem\w*"
    r"|Surface\w*|OffscreenSurface|BackingStore|Rhi\w*|OpenGL\w*|Drag|PageSize|PageLayout|PdfWriter|Printer\w*"
    r"|Undo\w*|SyntaxHighlighter|RubberBand|SizeGrip|Mdi\w*|Wizard\w*|LCD\w*|Accessible\w*|FileSystemModel"
    r"|FileIconProvider|Vector[234]D|Matrix[234]x[234]|Quaternion|Abstract(?:Button|Slider|SpinBox|ScrollArea"
    r"|ItemDelegate|GraphicsShapeItem|TextDocumentLayout))$")
_QT_INCLUDE_PATH = re.compile(r"^\s*#\s*include\s*<(Q[^>]*)>", re.MULTILINE)
_ANY_INCLUDE_PATH = re.compile(r"^\s*#\s*include\s*[<\"]([^>\"]+)[>\"]", re.MULTILINE)
_UI_FORM_INCLUDE = re.compile(r"(?:^|/)ui_\w+\.h$")
_VIZ_QT_INCLUDE = re.compile(r"(?:^|/)viz/backends/qt/")
_VIZ_QT_NAME = re.compile(r"\bviz::qt\b")
_CLASS_NAME = re.compile(r"\bQ[A-Z]\w*")


def is_ui_class(name: str) -> bool:
    """Whether the Qt class or forwarding header *name* belongs to Qt Widgets, Gui, OpenGL or Svg."""
    return bool(_UI_CLASS.match(name))


def is_ui_include(path: str) -> bool:
    """Whether ``#include <path>`` is a Qt Widgets/Gui/OpenGL/Svg header (``<QtWidgets>``, ``<QtGui/QColor>``, ...)."""
    parts = path.split("/")
    return bool(_UI_MODULE.match(parts[0])) or is_ui_class(parts[-1])


def classify_source(text: str) -> dict[str, Any]:
    """Qt tokens of one source file, whether it uses Qt at all and whether it is user-interface code by itself."""
    tokens = count_tokens(text, q_calls_only=True)
    code = _INCLUDE_LINE.sub("", strip_comments_and_strings(text))
    includes = _ANY_INCLUDE_PATH.findall(text)
    qt_includes = _QT_INCLUDE_PATH.findall(text)
    ui = (any(is_ui_include(path) for path in qt_includes)
          or any(_UI_FORM_INCLUDE.search(path) or _VIZ_QT_INCLUDE.search(path) for path in includes)
          or bool(_VIZ_QT_NAME.search(code))
          or any(is_ui_class(name) for name in _CLASS_NAME.findall(code)))
    return {"tokens": tokens, "qt": bool(tokens) or bool(qt_includes) or ui, "ui": ui}


def library_roots(repo_root: Path, scan_root: str) -> list[str]:
    """Library directories relative to ``scan_root``, deepest first so nested libraries win."""
    roots = [cmake.parent.relative_to(repo_root / scan_root).as_posix()
             for cmake in (repo_root / scan_root).rglob("CMakeLists.txt")
             if re.search(r"\badd_library\s*\(", cmake.read_text(encoding="utf-8", errors="replace"))]
    return sorted(roots, key=lambda root: (-root.count("/"), root))


_Q_FUNCTION = re.compile(r"q[A-Z]\w*$")
_CALL_OR_TEMPLATE = re.compile(r"\s*[(<]")


def count_tokens(text: str, q_calls_only: bool = False) -> dict[str, int]:
    """Qt tokens of *text* by category. With *q_calls_only* (tools and applications, whose code names Qt-typed
    variables ``qFile`` and has fields such as ``qGain``) a ``q[A-Z]...`` identifier counts only as a call or a
    template (``qDebug()``, ``qobject_cast<...>``) or as ``qApp``; the library counts keep the original rule."""
    code = _INCLUDE_LINE.sub("", strip_comments_and_strings(text))
    counts: dict[str, int] = {}
    for match in _TOKEN.finditer(code):
        if (q_calls_only and _Q_FUNCTION.match(match.group(0)) and match.group(0) != "qApp"
                and not _CALL_OR_TEMPLATE.match(code, match.end())):
            continue
        name = category(re.sub(r"\s*:$", ":", match.group(0)).replace(" ", ""))
        counts[name] = counts.get(name, 0) + 1
    return counts


def is_public_header(relative: str) -> bool:
    return relative.endswith((".h", ".hpp")) and "/detail/" not in f"/{relative}" and not relative.endswith("_p.h")


def scan(repo_root: Path, policy: dict[str, Any]) -> dict[str, dict[str, Any]]:
    scan_root = policy["scan_root"]
    roots = library_roots(repo_root, scan_root)
    excluded = tuple(policy.get("exclude_path_fragments", {}))
    libraries: dict[str, dict[str, Any]] = {
        root: {"tokens": 0, "by_category": {}, "public_header_includes": 0, "q_object": 0, "files": 0}
        for root in roots}
    for path in sorted((repo_root / scan_root).rglob("*")):
        relative = path.relative_to(repo_root / scan_root).as_posix()
        if path.suffix not in EXTENSIONS or not path.is_file() or any(f in f"/{relative}" for f in excluded):
            continue
        library = next((root for root in roots if relative.startswith(root + "/")), None)
        if library is None:
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        entry = libraries[library]
        entry["files"] += 1
        for name, value in count_tokens(text).items():
            entry["by_category"][name] = entry["by_category"].get(name, 0) + value
            entry["tokens"] += value
        entry["q_object"] += len(re.findall(r"\bQ_OBJECT\b", strip_comments_and_strings(text)))
        if is_public_header(path.relative_to(repo_root / scan_root / library).as_posix()):
            entry["public_header_includes"] += len(_INCLUDE.findall(strip_comments_and_strings(text)))
    for root, entry in libraries.items():
        cmake = (repo_root / scan_root / root / "CMakeLists.txt").read_text(encoding="utf-8", errors="replace")
        modules: set[str] = set()
        for listed, single in _MODULES.findall(strip_comments_and_strings(cmake)):
            modules.update(listed.split() if listed else [single])
        entry["modules"] = sorted(m for m in modules if not m.startswith("$"))
        entry["by_category"] = dict(sorted(entry["by_category"].items()))
    return libraries


def _cmake_modules(texts: list[str]) -> list[str]:
    modules: set[str] = set()
    for text in texts:
        for listed, single in _MODULES.findall(strip_comments_and_strings(text)):
            modules.update(listed.split() if listed else [single])
    return sorted(m for m in modules if not m.startswith("$"))


def unit_roots(repo_root: Path, scope: dict[str, Any]) -> list[str]:
    """Unit directories relative to the scope root: every directory ``depth`` levels down that has a CMakeLists.txt,
    and every such child of a ``split`` directory (application plugins), deepest first so nested units win."""
    base = repo_root / scope["scan_root"]
    if not base.is_dir():
        return []
    candidates = [path for path in base.glob("/".join(["*"] * scope.get("depth", 1))) if path.is_dir()]
    for split in scope.get("split", []):
        candidates += [path for path in (base / split).glob("*") if path.is_dir()]
    roots = {path.relative_to(base).as_posix() for path in candidates if (path / "CMakeLists.txt").is_file()}
    return sorted(roots, key=lambda root: (-root.count("/"), root))


def scan_units(repo_root: Path, scope: dict[str, Any], excluded: tuple[str, ...]) -> dict[str, dict[str, Any]]:
    """Qt usage per tool, application or example unit, with its Qt files split into UI and non-UI files. A backend
    host file of the scope (``backend_host_files``) is no Qt code while it has no Qt token and no Qt include."""
    base = repo_root / scope["scan_root"]
    host_files = {name for name in scope.get("backend_host_files", {}) if not name.startswith("$")}
    roots = unit_roots(repo_root, scope)
    units: dict[str, dict[str, Any]] = {root: {"tokens": 0, "by_category": {}, "non_ui_tokens": 0,
                                               "ui_replaceable_tokens": 0, "files": 0, "ui_files": 0,
                                               "non_ui_files": 0} for root in roots}
    cmakes: dict[str, list[str]] = {root: [] for root in roots}
    sources: dict[str, dict[Path, dict[str, Any]]] = {root: {} for root in roots}
    for path in sorted(base.rglob("*")) if roots else []:
        relative = path.relative_to(base).as_posix()
        if not path.is_file() or any(f in f"/{relative}" for f in excluded):
            continue
        unit = next((root for root in roots if relative.startswith(root + "/")), None)
        if unit is None:
            continue
        if path.name == "CMakeLists.txt":
            cmakes[unit].append(path.read_text(encoding="utf-8", errors="replace"))
        elif path.suffix in EXTENSIONS:
            text = path.read_text(encoding="utf-8", errors="replace")
            info = classify_source(text)
            if relative in host_files and not info["tokens"] and not _QT_INCLUDE_PATH.search(text):
                info = {**info, "qt": False, "ui": False}
            sources[unit][path] = info
    for unit, files in sources.items():
        entry = units[unit]
        for path, info in files.items():
            # A header and its source are one class: either being UI code makes both UI code.
            partners = [path.with_suffix(ext) for ext in EXTENSIONS if ext != path.suffix]
            form = path.with_suffix(".ui").is_file() or (path.parent / "FormFiles" / f"{path.stem}.ui").is_file()
            ui = info["ui"] or form or any(files.get(partner, {}).get("ui") for partner in partners)
            count = sum(info["tokens"].values())
            entry["files"] += 1
            entry["tokens"] += count
            for name, value in info["tokens"].items():
                entry["by_category"][name] = entry["by_category"].get(name, 0) + value
            if info["qt"] or form:
                entry["ui_files" if ui else "non_ui_files"] += 1
                if not ui:
                    entry["non_ui_tokens"] += count
                else:
                    entry["ui_replaceable_tokens"] += sum(info["tokens"].get(c, 0) for c in REPLACEABLE)
        entry["by_category"] = dict(sorted(entry["by_category"].items()))
        entry["modules"] = _cmake_modules(cmakes[unit])
    return units


def unit_is_qt_free(unit: dict[str, Any]) -> bool:
    return unit["tokens"] == 0 and not unit["modules"] and unit["ui_files"] == 0 and unit["non_ui_files"] == 0


def unit_report(repo_root: Path, scope: dict[str, Any], excluded: tuple[str, ...]) -> dict[str, Any]:
    units = scan_units(repo_root, scope, excluded)
    return {
        "scan_root": scope["scan_root"],
        "kept": {k: v for k, v in scope.get("kept", {}).items() if not k.startswith("$")},
        "summary": {
            "units": len(units),
            "with_qt": sorted(name for name, unit in units.items() if not unit_is_qt_free(unit)),
            "tokens": sum(unit["tokens"] for unit in units.values()),
            "non_ui_tokens": sum(unit["non_ui_tokens"] for unit in units.values()),
            "ui_replaceable_tokens": sum(unit["ui_replaceable_tokens"] for unit in units.values()),
            "ui_files": sum(unit["ui_files"] for unit in units.values()),
            "non_ui_files": sum(unit["non_ui_files"] for unit in units.values()),
            "files": sum(unit["files"] for unit in units.values()),
        },
        "units": dict(sorted(units.items())),
    }


def build_report(repo_root: Path = REPO_ROOT, policy: dict[str, Any] | None = None) -> dict[str, Any]:
    policy = policy or json.loads(POLICY_FILE.read_text(encoding="utf-8"))
    libraries = scan(repo_root, policy)
    report = {
        "schema_version": 1,
        "generated_by": "scripts/quality/audit_qt_usage.py",
        "policy": "scripts/quality/qt_usage_policy.json",
        "qt_by_design": policy.get("qt_by_design", []),
        "kept": {k: v for k, v in policy.get("kept", {}).items() if not k.startswith("$")},
        "summary": {
            "libraries": len(libraries),
            "qt_free": sorted(name for name, lib in libraries.items() if lib["tokens"] == 0 and not lib["modules"]),
            "tokens": sum(lib["tokens"] for lib in libraries.values()),
            "gui_outside_design": sorted(name for name, lib in libraries.items()
                                         if name not in policy.get("qt_by_design", [])
                                         and ({"Gui", "Widgets"} & set(lib["modules"]) or lib["by_category"].get("gui"))),
        },
        "libraries": dict(sorted(libraries.items())),
    }
    excluded = tuple(policy.get("exclude_path_fragments", {}))
    for name in UNIT_SCOPES:
        if name in policy:
            report[name] = unit_report(repo_root, policy[name], excluded)
    return report


def check_ceilings(report: dict[str, Any], policy: dict[str, Any]) -> list[str]:
    """Fail any library above its ceiling or using a Qt module it did not use before; new libraries need a ceiling."""
    ceilings = {k: v for k, v in policy.get("ceilings", {}).items() if not k.startswith("$")}
    failures: list[str] = []
    for name, lib in report["libraries"].items():
        limit = ceilings.get(name)
        if limit is None:
            failures.append(f"{name}: no ceiling")
            continue
        for metric in ("tokens", "public_header_includes"):
            if lib[metric] > limit[metric]:
                failures.append(f"{name}: {metric} {lib[metric]} > ceiling {limit[metric]}")
        # Per category too, so a std-replaceable type (containers, threads, files, ...) cannot come back while
        # an equal number of other tokens goes.
        if "by_category" in limit:
            for group, count in lib["by_category"].items():
                if count > limit["by_category"].get(group, 0):
                    failures.append(f"{name}: {group} {count} > ceiling {limit['by_category'].get(group, 0)}")
        gained = sorted(set(lib["modules"]) - set(limit["modules"]))
        if gained:
            failures.append(f"{name}: links Qt {', '.join(gained)}, not allowed by its ceiling")
    for scope in UNIT_SCOPES:
        if scope in report:
            failures += check_unit_ceilings(report[scope], policy.get(scope, {}))
    return failures


def check_unit_ceilings(scope_report: dict[str, Any], scope_policy: dict[str, Any]) -> list[str]:
    """Fail any tool, application or example above its ceiling; a Qt-free unit may not gain a single Qt file, and in
    a Qt-free scope (``"qt_free": true``) every unit is Qt-free."""
    ceilings = {k: v for k, v in scope_policy.get("ceilings", {}).items() if not k.startswith("$")}
    failures: list[str] = []
    for name, unit in scope_report["units"].items():
        label = f"{scope_report['scan_root']}/{name}"
        limit = {"qt_free": True} if scope_policy.get("qt_free") else ceilings.get(name)
        if limit is None:
            failures.append(f"{label}: no ceiling")
            continue
        if limit.get("qt_free"):
            if not unit_is_qt_free(unit):
                failures.append(f"{label}: {'must be' if scope_policy.get('qt_free') else 'was'} Qt-free, now "
                                f"{unit['tokens']} Qt tokens in "
                                f"{unit['ui_files'] + unit['non_ui_files']} files"
                                + (f", links Qt {', '.join(unit['modules'])}" if unit["modules"] else ""))
            continue
        for metric in ("tokens", "non_ui_tokens", "non_ui_files"):
            if unit[metric] > limit[metric]:
                failures.append(f"{label}: {metric} {unit[metric]} > ceiling {limit[metric]}")
        for group, count in unit["by_category"].items():
            if count > limit.get("by_category", {}).get(group, 0):
                failures.append(f"{label}: {group} {count} > ceiling {limit.get('by_category', {}).get(group, 0)}")
        gained = sorted(set(unit["modules"]) - set(limit["modules"]))
        if gained:
            failures.append(f"{label}: links Qt {', '.join(gained)}, not allowed by its ceiling")
    return failures


def current_ceilings(report: dict[str, Any]) -> dict[str, Any]:
    """Ceilings equal to today's counts, for lowering the policy after Qt was removed."""
    ceilings: dict[str, Any] = {}
    for name, lib in report["libraries"].items():
        ceilings[name] = {"tokens": lib["tokens"], "public_header_includes": lib["public_header_includes"],
                          "modules": lib["modules"]}
        if lib["tokens"]:
            ceilings[name]["by_category"] = lib["by_category"]
    return ceilings


def current_unit_ceilings(scope_report: dict[str, Any]) -> dict[str, Any]:
    """Tool or application ceilings equal to today's counts; Qt-free units are marked ``qt_free``."""
    ceilings: dict[str, Any] = {}
    for name, unit in scope_report["units"].items():
        if unit_is_qt_free(unit):
            ceilings[name] = {"qt_free": True}
            continue
        ceilings[name] = {metric: unit[metric] for metric in ("tokens", "non_ui_tokens", "non_ui_files", "modules")}
        if unit["tokens"]:
            ceilings[name]["by_category"] = unit["by_category"]
    return ceilings


def g13_summary(report: dict[str, Any]) -> dict[str, Any]:
    """The numbers of the G13 dashboard rows: libraries, command-line tools, applications and examples."""
    libraries = report["libraries"]
    design = report["qt_by_design"]
    summary: dict[str, Any] = {"libraries": {
        "count": len(libraries),
        "qt_free": len(report["summary"]["qt_free"]),
        "qt_by_design": design,
        "tokens_by_design": sum(libraries[name]["tokens"] for name in design if name in libraries),
        "with_qt_outside_design": sorted(name for name, lib in libraries.items()
                                         if name not in design and (lib["tokens"] or lib["modules"])),
    }}
    if "tools" in report:
        tools = report["tools"]
        summary["tools"] = {
            "count": tools["summary"]["units"],
            "with_qt": tools["summary"]["with_qt"],
            **{key: tools["summary"][key]
               for key in ("tokens", "non_ui_tokens", "non_ui_files", "ui_replaceable_tokens")},
            "with_qt_outside_window": sorted(name for name, unit in tools["units"].items()
                                             if unit["non_ui_files"] or unit["ui_replaceable_tokens"]),
        }
    if "applications" in report:
        apps = report["applications"]
        summary["applications"] = {
            "count": apps["summary"]["units"],
            **{key: apps["summary"][key] for key in ("tokens", "non_ui_tokens", "ui_files", "non_ui_files")},
            "with_non_ui_qt": sorted(name for name, unit in apps["units"].items() if unit["non_ui_files"]),
        }
    if "examples" in report:
        examples = report["examples"]
        summary["examples"] = {
            "count": examples["summary"]["units"],
            "with_qt": examples["summary"]["with_qt"],
            "tokens": examples["summary"]["tokens"],
        }
    return summary


def g13_rows(g13: dict[str, Any]) -> list[tuple[str, str, bool]]:
    """(criterion, current value, met) per G13 scope, shared by the quality dashboard and the website page."""
    libs = g13["libraries"]
    outside = libs["with_qt_outside_design"]
    rows = [("Libraries Qt-free except `viz_qt`",
             f"{libs['qt_free']} of {libs['count']} libraries Qt-free; {libs['tokens_by_design']:,} Qt tokens in "
             + ", ".join(f"`{name}`" for name in libs["qt_by_design"])
             + (f"; Qt outside it: {', '.join(outside)}" if outside else ""),
             not outside)]
    tools = g13.get("tools")
    if tools:
        rows.append(("Command-line tools Qt-free except window code",
                     f"{len(tools['with_qt'])} of {tools['count']} tools use Qt "
                     f"({', '.join(tools['with_qt']) or 'none'});"
                     f" {tools['non_ui_tokens']} Qt tokens in {tools['non_ui_files']} non-window files,"
                     f" {tools['ui_replaceable_tokens']} std-replaceable tokens in window files"
                     + (f" ({', '.join(tools['with_qt_outside_window'])})" if tools["with_qt_outside_window"] else ""),
                     not tools["with_qt_outside_window"]))
    apps = g13.get("applications")
    if apps:
        rows.append(("Applications: no Qt in non-UI files",
                     f"{apps['non_ui_files']} non-UI files with {apps['non_ui_tokens']:,} Qt tokens in "
                     f"{len(apps['with_non_ui_qt'])} of {apps['count']} applications and MNE Scan plugins; "
                     f"{apps['ui_files']} UI files, {apps['tokens']:,} Qt tokens in all",
                     apps["non_ui_files"] == 0))
    examples = g13.get("examples")
    if examples:
        rows.append(("Examples Qt-free",
                     f"{len(examples['with_qt'])} of {examples['count']} examples use Qt"
                     + (f" ({', '.join(examples['with_qt'])})" if examples["with_qt"] else "")
                     + f"; {examples['tokens']} Qt tokens",
                     not examples["with_qt"]))
    return rows


def render_markdown(report: dict[str, Any]) -> str:
    summary = report["summary"]
    categories = sorted({c for lib in report["libraries"].values() for c in lib["by_category"]})
    lines = [
        "# MNE-CPP Qt usage per library, tool, application and example",
        "",
        "Generated by `scripts/quality/audit_qt_usage.py`. Do not edit by hand.",
        "Qt identifiers in code with comments, string literals and `#include` lines removed; each library's count may"
        " only fall (gate G13).",
        "",
        f"{summary['libraries']} libraries, {summary['tokens']:,} Qt tokens. Qt-free: "
        + (", ".join(f"`{name}`" for name in summary["qt_free"]) or "none") + ". Qt Gui outside "
        + ", ".join(f"`{name}`" for name in report["qt_by_design"]) + ": "
        + (", ".join(f"`{name}`" for name in summary["gui_outside_design"]) or "none") + ".",
        "",
        "| Library | Qt modules | Tokens | Public-header includes | Q_OBJECT | " + " | ".join(categories) + " |",
        "|---|---|---:|---:|---:|" + "---:|" * len(categories),
    ]
    for name, lib in report["libraries"].items():
        cells = " | ".join(f"{lib['by_category'].get(c, 0):,}" for c in categories)
        lines.append(f"| `{name}` | {' '.join(lib['modules']) or '—'} | {lib['tokens']:,} "
                     f"| {lib['public_header_includes']:,} | {lib['q_object']:,} | {cells} |")
    if report["kept"]:
        lines += ["", "## Kept Qt uses (D16)", "", "| Library | Use | Reason |", "|---|---|---|"]
        for name, uses in sorted(report["kept"].items()):
            lines += [f"| `{name}` | {use} | {reason} |" for use, reason in sorted(uses.items())]
    for scope, title in (("tools", "Command-line tools"), ("applications", "Applications"), ("examples", "Examples")):
        if scope in report:
            lines += render_units_markdown(report[scope], title)
    return "\n".join(lines) + "\n"


def render_units_markdown(scope_report: dict[str, Any], title: str) -> list[str]:
    summary = scope_report["summary"]
    units = scope_report["units"]
    with_qt = [name for name in units if name in summary["with_qt"]]
    qt_free = [name for name in units if name not in summary["with_qt"]]
    categories = sorted({c for name in with_qt for c in units[name]["by_category"]})
    lines = [
        "", f"## {title}", "",
        f"Units under `{scope_report['scan_root']}`. UI files include a Qt Widgets/Gui/OpenGL/Svg header, use such a"
        " class, have a Qt Designer form or host a `viz_qt` class (a header and its source count together); non-UI"
        " files use Qt for anything else. \"Replaceable in UI files\" counts Qt containers, files, threads, JSON,"
        " network, random numbers, regular expressions and smart pointers inside UI files. Tokens, non-UI tokens and"
        " non-UI files may only fall; a Qt-free unit stays Qt-free (G13, T10.8).",
        "",
        f"{summary['units']} units, {len(with_qt)} with Qt: {summary['tokens']:,} Qt tokens,"
        f" {summary['non_ui_tokens']:,} of them in non-UI files; {summary['ui_files']:,} UI and"
        f" {summary['non_ui_files']:,} non-UI files with Qt of {summary['files']:,} source files.",
    ]
    if with_qt:
        lines += [
            "",
            "| Unit | Qt modules | Tokens | Non-UI tokens | Replaceable in UI files | UI files | Non-UI files "
            "| Source files | " + " | ".join(categories) + " |",
            "|---|---|---:|---:|---:|---:|---:|---:|" + "---:|" * len(categories),
        ]
        for name in with_qt:
            unit = units[name]
            cells = " | ".join(f"{unit['by_category'].get(c, 0):,}" for c in categories)
            lines.append(f"| `{name}` | {' '.join(unit['modules']) or '—'} | {unit['tokens']:,} "
                         f"| {unit['non_ui_tokens']:,} | {unit['ui_replaceable_tokens']:,} | {unit['ui_files']:,} "
                         f"| {unit['non_ui_files']:,} "
                         f"| {unit['files']:,} | {cells} |")
    lines += ["", f"Qt-free ({len(qt_free)}): " + (", ".join(f"`{name}`" for name in qt_free) or "none") + "."]
    if scope_report["kept"]:
        lines += ["", "| Unit | Kept use | Reason |", "|---|---|---|"]
        for name, uses in sorted(scope_report["kept"].items()):
            lines += [f"| `{name}` | {use} | {reason} |" for use, reason in sorted(uses.items())]
    return lines


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--json", type=Path, dest="json_path", help="write the JSON report")
    parser.add_argument("--markdown", type=Path, help="write the Markdown summary")
    parser.add_argument("--ceilings", action="store_true",
                        help="fail if a library, tool, application or example exceeds its policy ceiling")
    parser.add_argument("--print-ceilings", nargs="?", const="libraries", choices=("libraries", *UNIT_SCOPES),
                        help="print ceilings equal to today's counts (libraries by default)")
    args = parser.parse_args(argv)

    report = build_report()
    if args.ceilings:
        failures = check_ceilings(report, json.loads(POLICY_FILE.read_text(encoding="utf-8")))
        for failure in failures:
            print(f"ERROR {failure}")
        print("OK: no library, tool, application or example uses more Qt than its ceiling." if not failures
              else f"{len(failures)} over ceiling")
        return 1 if failures else 0
    if args.print_ceilings == "libraries":
        print(json.dumps(current_ceilings(report), indent=2))
    elif args.print_ceilings:
        print(json.dumps(current_unit_ceilings(report[args.print_ceilings]), indent=2))
    if args.json_path:
        args.json_path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    if args.markdown:
        args.markdown.write_text(render_markdown(report), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
