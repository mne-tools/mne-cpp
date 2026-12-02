#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Fixtures for the duplicate mne:: symbol gate and the class-name check (D30).
"""Fixtures for ``check_duplicate_symbols.py`` (symbols and ``--classes``) and its CI wiring."""

from __future__ import annotations

import contextlib
import importlib.util
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path

_QUALITY_DIR = Path(__file__).resolve().parent.parent
_WORKFLOW = _QUALITY_DIR.parents[1] / ".github" / "workflows" / "_reusable-tests.yml"


def _load(name: str):
    spec = importlib.util.spec_from_file_location(name, _QUALITY_DIR / f"{name}.py")
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


dup = _load("check_duplicate_symbols")
decls = sys.modules["cpp_declarations"]

POLICY = {"library_abbreviations": ["Inv", "Fs", "Mne", "Ml"], "real_names": ["Fiff", "FreeSurfer"]}


def _library(root: Path, name: str, files: dict[str, str]) -> Path:
    folder = root / "src" / "libs" / "mne" / name
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "CMakeLists.txt").write_text(f"project(mne_{name})\nadd_library(${{PROJECT_NAME}} x.cpp)\n")
    for relative, text in files.items():
        (folder / relative).parent.mkdir(parents=True, exist_ok=True)
        (folder / relative).write_text(text)
    return folder


def _run(argv: list[str]) -> tuple[int, str]:
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        status = dup.main(argv)
    return status, out.getvalue()


class ParsingTests(unittest.TestCase):
    def test_darwin_keeps_strong_mne_definitions_only(self):
        nm = "\n".join([
            "0000000000001000 (__TEXT,__text) external __ZN3mne13buildDateTimeEv",
            "0000000000002000 (__TEXT,__text) weak external __ZN3mne6Linalg4sortIiEEvv",
            "0000000000003000 (__TEXT,__text) external __ZN5Eigen3fooEv",
            "0000000000004000 (__DATA,__data) external __ZNK3mne8Info4sizeEv",
        ])
        self.assertEqual(dup.strong_symbols_darwin(nm), {"__ZN3mne13buildDateTimeEv", "__ZNK3mne8Info4sizeEv"})

    def test_elf_keeps_strong_mne_definitions_only(self):
        nm = "\n".join([
            "0000000000001000 T _ZN3mne13buildDateTimeEv",
            "0000000000002000 W _ZN3mne6Linalg4sortIiEEvv",
            "0000000000003000 V _ZN3mne1xE",
            "0000000000004000 B _ZN3mne5countE",
            "0000000000005000 T _ZN5Eigen3fooEv",
        ])
        self.assertEqual(dup.strong_symbols_elf(nm), {"_ZN3mne13buildDateTimeEv", "_ZN3mne5countE"})

    def test_duplicates_lists_every_owner(self):
        found = dup.duplicates({"libmne_core.so": {"a", "b"}, "libmne_inv.so": {"b"}, "libmne_io.so": {"b", "c"}})
        self.assertEqual(found, {"b": ["libmne_core.so", "libmne_inv.so", "libmne_io.so"]})

    def test_missing_libraries_is_an_error(self):
        self.assertEqual(dup.main([str(_QUALITY_DIR)]), 2)


class ClassCollectorTests(unittest.TestCase):
    HEADER = """
// class InComment { };
/* struct InBlockComment { }; */
#define MAKE(x) class x {}
namespace mne {
class Forward;
struct Point;
template <typename T> class Grid;
const char* text = "class InString { };";
class MNE_EXPORT Forward final : public Base<int>
{
public:
    class Nested { };
    struct Also { int x; };
    bool operator==(const Forward& other) const;
};
inline bool Forward::operator==(const Forward& other) const { return true; }
template <typename T, class U = int>
class Grid { T m; };
template <> class Grid<float> { };
enum class Kind : int { a, b };
enum Plain { c, d };
struct Point { double x{1'000.5}; };
namespace detail { class Hidden { }; }
namespace { class Anonymous { }; }
} // namespace mne
namespace mne::viz { class Figure { }; }
"""

    def test_namespace_scope_definitions_only(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            _library(root, "fwd", {"forward.h": self.HEADER})
            found = decls.collect_classes(root / "src" / "libs", root)
        self.assertEqual(sorted((d.name, d.kind) for d in found),
                         [("Figure", "class"), ("Forward", "class"), ("Grid", "class"), ("Kind", "enum class"),
                          ("Point", "struct")])
        self.assertEqual({d.library for d in found}, {"fwd"})
        self.assertEqual(next(d.line for d in found if d.name == "Forward"), 10)

    def test_two_headers_with_the_same_class_fail_with_both_locations(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            _library(root, "inv", {"a.h": "namespace mne {\nclass Operator { };\n}\n"})
            _library(root, "fwd", {"detail/b.h": "namespace mne {\n\nclass Operator\n{\n};\n}\n",
                                   "c.h": "namespace mne { class Operator; }\n"})
            policy = root / "policy.json"
            policy.write_text(json.dumps(POLICY))
            status, out = _run(["--classes", "--libs-dir", str(root / "src" / "libs"), "--root", str(root),
                                "--policy", str(policy)])
        self.assertEqual(status, 1)
        self.assertIn("Operator: src/libs/mne/fwd/detail/b.h:3, src/libs/mne/inv/a.h:2", out)
        self.assertIn("1 class name(s) defined in more than one header", out)


class PrefixRuleTests(unittest.TestCase):
    def test_camel_case_prefixes_only(self):
        abbreviations = POLICY["library_abbreviations"]
        cases = {"InvOperator": "Inv", "INVOperator": "Inv", "MNEOperator": "Mne", "MlModel": "Ml", "FsLabel": "Fs",
                 "Inverse": None, "Invalid": None, "FiffStream": None, "Fs": None, "MneIo": "Mne",
                 "FreeSurferSurface": None, "MLModel": "Ml", "Ml2Model": "Ml"}
        for name, prefix in cases.items():
            with self.subTest(name=name):
                self.assertEqual(dup.abbreviation_prefix(name, abbreviations, POLICY["real_names"]), prefix)

    def _tree(self, root: Path, offenders: list[dict[str, str]]) -> Path:
        _library(root, "inv", {"inv_operator.h": "namespace mne {\nclass InvOperator { };\nclass Inverse { };\n}\n"})
        policy = root / "policy.json"
        policy.write_text(json.dumps({**POLICY, "prefix_offenders": offenders}))
        return policy

    def _check(self, root: Path, policy: Path, *extra: str) -> tuple[int, str]:
        return _run(["--classes", "--libs-dir", str(root / "src" / "libs"), "--root", str(root), "--policy",
                     str(policy), *extra])

    def test_listed_offender_passes_and_unlisted_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            listed = {"name": "InvOperator", "header": "src/libs/mne/inv/inv_operator.h"}
            self.assertEqual(self._check(root, self._tree(root, [listed]))[0], 0)
            status, out = self._check(root, self._tree(root, []))
        self.assertEqual(status, 1)
        self.assertIn("InvOperator starts with the library abbreviation 'Inv'", out)

    def test_stale_entry_fails_and_update_drops_it(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            entries = [{"name": "InvOperator", "header": "src/libs/mne/inv/inv_operator.h"},
                       {"name": "InvGone", "header": "src/libs/mne/inv/inv_gone.h"}]
            policy = self._tree(root, entries)
            status, out = self._check(root, policy)
            self.assertEqual(status, 1)
            self.assertIn("InvGone is listed but no longer a prefix offender", out)
            self.assertEqual(self._check(root, policy, "--update")[0], 0)
            self.assertEqual(json.loads(policy.read_text())["prefix_offenders"], entries[:1])
            self.assertEqual(self._check(root, policy)[0], 0)

    def test_nothing_to_check_is_an_error(self):
        self.assertEqual(_run([])[0], 2)

    def test_committed_policy_matches_the_tree(self):
        status, out = _run(["--classes"])
        self.assertEqual(status, 0, out)


class WorkflowTests(unittest.TestCase):
    def test_ci_runs_the_check_after_the_build(self):
        text = _WORKFLOW.read_text(encoding="utf-8")
        self.assertIn("scripts/quality/check_duplicate_symbols.py", text)

    def test_quality_jobs_check_class_names(self):
        for name in ("pull-request.yml", "staging.yml", "main.yml"):
            text = (_WORKFLOW.parent / name).read_text(encoding="utf-8")
            with self.subTest(workflow=name):
                self.assertIn("python3 scripts/quality/check_duplicate_symbols.py --classes", text)


if __name__ == "__main__":
    unittest.main()
