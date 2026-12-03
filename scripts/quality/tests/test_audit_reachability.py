# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Tests for scripts/quality/audit_reachability.py.
"""Fixtures for the reachability report and its ratchet (D31, T13.10)."""

from __future__ import annotations

import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import audit_reachability as audit  # noqa: E402

_WORKFLOWS = Path(__file__).resolve().parents[3] / ".github" / "workflows"

LIBRARY = {
    # A -> (member run, in a.cpp) -> B -> (b.cpp) -> C: the fixed point follows class -> cpp -> class.
    "a.h": "namespace mne {\nclass A\n{\npublic:\n    void run();\n};\n}\n",
    "a.cpp": "#include \"a.h\"\n#include \"b.h\"\nusing namespace mne;\nvoid A::run()\n{\n    B b;\n    b.go();\n}\n",
    "b.h": "namespace mne {\nclass B\n{\npublic:\n    void go();\n};\n}\n",
    "b.cpp": "namespace mne {\nnamespace {\nint helper()\n{\n    return C::value();\n}\n}\n"
             "void B::go()\n{\n    helper();\n}\n}\n",
    "c.h": "namespace mne {\nstruct C\n{\n    static int value() { return 1; }\n};\n}\n",
    # D is only named in comments and strings of the root, and used by a test.
    "d.h": "namespace mne {\nclass D\n{\n};\n}\n",
    # E is reached, but its member unused() is not called: F, used only there, is not reached. G is used by a
    # virtual member, which a framework may call, so it is reached with E.
    "e.h": "namespace mne {\nclass E : public Base\n{\npublic:\n    void unused();\n    void draw() override;\n};\n}\n",
    "e.cpp": "namespace mne {\nvoid E::unused()\n{\n    F f;\n}\nvoid E::draw()\n{\n    G g;\n}\n}\n",
    "f.h": "namespace mne {\nclass F\n{\n};\n}\n",
    "g.h": "namespace mne {\nclass G\n{\n};\n}\n",
    # A factory: a program registers Plugin with the registry explicitly (T13.7).
    "widget_registry.h": "namespace mne {\nclass WidgetRegistry\n{\npublic:\n    static WidgetRegistry& instance();\n"
                         "    void register_widget(const char* name);\n};\n}\n",
    "plugin.h": "namespace mne {\nclass Plugin\n{\n};\nvoid register_plugin();\n}\n",
    "plugin.cpp": "#include \"widget_registry.h\"\nvoid mne::register_plugin()\n{\n"
                  "    mne::WidgetRegistry::instance().register_widget(\"plugin\");\n    mne::Plugin p;\n}\n",
}

# Library code that registers itself when the library is loaded, which a static link drops.
SELF_REGISTRATION = {
    "registrar.cpp": "#include \"widget_registry.h\"\nnamespace {\nstruct Registrar\n{\n    Registrar()\n    {\n"
                     "        mne::register_plugin();\n    }\n};\nconst Registrar kRegistrar;\n}\n",
    "lambda.cpp": "#include \"widget_registry.h\"\nnamespace {\nconst bool kRegistered = [] {\n"
                  "    mne::WidgetRegistry::instance().register_widget(\"x\");\n    return true;\n}();\n}\n",
    "startup.cpp": "namespace {\nvoid start()\n{\n}\n}\nQ_COREAPP_STARTUP_FUNCTION(start)\n",
    # Namespace-scope objects that register nothing are fine.
    "table.cpp": "namespace {\nstruct Entry\n{\n    int value;\n};\nconst Entry kTable[] = {{1}, {2}};\n}\n",
}


def _tree(root: Path, main: str) -> None:
    library = root / "src" / "libs" / "mne" / "demo"
    library.mkdir(parents=True)
    (library / "CMakeLists.txt").write_text("project(mne_demo)\nadd_library(${PROJECT_NAME} a.cpp)\n")
    for name, text in LIBRARY.items():
        (library / name).write_text(text)
    tool = root / "src" / "tools" / "mne_demo"
    tool.mkdir(parents=True)
    (tool / "main.cpp").write_text(main)
    test = root / "src" / "tests" / "test_demo"
    test.mkdir(parents=True)
    (test / "test_demo.cpp").write_text("mne::D d;\n")


MAIN = ("// D is mentioned in a comment\n/* D */\nint main()\n{\n    const char* s = \"D\";\n    mne::A a;\n"
        "    a.run();\n    mne::E e;\n    return 0;\n}\n")


def _unreached(report: dict) -> list[str]:
    return sorted(entry["name"] for entry in report["unreached"])


class ReachabilityTests(unittest.TestCase):
    def test_fixed_point_through_class_cpp_class(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            _tree(root, MAIN)
            report = audit.build_report(root)
        self.assertEqual(_unreached(report), ["D", "F", "Plugin", "WidgetRegistry"])
        self.assertEqual(report["reached_from"]["C"], "b.cpp:3 (function helper)")
        self.assertEqual(report["unreached_members"], {"E": ["unused"]})
        entry = next(e for e in report["unreached"] if e["name"] == "D")
        self.assertEqual((entry["library"], entry["header"], entry["tests"], entry["loc"]),
                         ("demo", "src/libs/mne/demo/d.h", ["test_demo"], 3))

    def test_registered_class_is_reached_through_its_register_function(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            _tree(root, MAIN.replace("return 0;", "mne::register_plugin();\n    return 0;"))
            report = audit.build_report(root)
        self.assertEqual(_unreached(report), ["D", "F"])
        self.assertEqual(report["reached_from"]["Plugin"], "plugin.cpp:2 (function register_plugin)")
        self.assertEqual(report["self_registrations"], [])

    def test_self_registration_fails_the_check(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            _tree(root, MAIN)
            for name, text in SELF_REGISTRATION.items():
                (root / "src" / "libs" / "mne" / "demo" / name).write_text(text)
            report = audit.build_report(root)
            found = [(Path(e["file"]).name, e["line"], e["name"], e["registers"]) for e in report["self_registrations"]]
            self.assertEqual(found, [("lambda.cpp", 3, "kRegistered", "WidgetRegistry"),
                                     ("registrar.cpp", 10, "kRegistrar", "register_plugin"),
                                     ("startup.cpp", 6, "Q_COREAPP_STARTUP_FUNCTION", "QCoreApplication")])
            status, out = self._check(root, self._policy(root, ["D", "F", "Plugin", "WidgetRegistry"]))
        self.assertEqual(status, 1)
        self.assertIn("registrar.cpp:10: kRegistrar registers with register_plugin when the library is loaded", out)
        self.assertIn("offer a register_<name>() function that programs call instead (T13.7)", out)

    def test_why_follows_the_chain_to_a_root(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            _tree(root, MAIN)
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                status = audit.main(["--root", str(root), "--policy", str(self._policy(root, [])), "--why", "C"])
        self.assertEqual(status, 0)
        self.assertEqual(out.getvalue().splitlines(), [
            "C <- b.cpp:3 (function helper)",
            "helper <- b.cpp:8 (member B)",
            "B <- a.cpp:4 (member A)",
            "A <- src/tools/mne_demo/main.cpp",
        ])

    def _policy(self, root: Path, names: list[str]) -> Path:
        path = root / "policy.json"
        path.write_text(json.dumps({"roots": ["src/tools"], "unreached": [
            {"name": name, "header": f"src/libs/mne/demo/{name.lower()}.h", "reason": "T13.10 pending"}
            for name in names]}))
        return path

    def _check(self, root: Path, policy: Path, *extra: str) -> tuple[int, str]:
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = audit.main(["--root", str(root), "--policy", str(policy), "--check", *extra])
        return status, out.getvalue()

    def test_ratchet(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            _tree(root, MAIN)
            listed = ["D", "F", "Plugin", "WidgetRegistry"]
            self.assertEqual(self._check(root, self._policy(root, listed))[0], 0)
            # An unreached class that is not listed fails
            status, out = self._check(root, self._policy(root, listed[1:]))
            self.assertEqual(status, 1)
            self.assertIn("src/libs/mne/demo/d.h: D (3 lines) is reached from no tool", out)
            # A listed class that is reached now, or gone, is stale
            policy = self._policy(root, listed + ["A", "Gone"])
            status, out = self._check(root, policy)
            self.assertEqual(status, 1)
            self.assertIn("A is listed in reachability_policy.json but is reached now or gone", out)
            self.assertIn("Gone is listed", out)
            self.assertEqual(self._check(root, policy, "--update")[0], 0)
            self.assertEqual([e["name"] for e in json.loads(policy.read_text())["unreached"]], listed)

    def test_entry_without_reason_fails(self) -> None:
        violations, _ = audit.problems({"unreached": []}, {"unreached": [{"name": "X"}]})
        self.assertEqual(len(violations), 1)
        self.assertIn("needs a 'name' and a 'reason'", violations[0])

    def test_markdown_lists_unreached_classes_per_library(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            _tree(root, MAIN)
            text = audit.render_markdown(audit.build_report(root))
        self.assertIn("| `demo` | 9 | 4 | ", text)
        self.assertIn("| `D` | `src/libs/mne/demo/d.h` | 3 | test_demo |", text)

    def test_committed_policy_matches_the_tree(self) -> None:
        violations, _ = audit.problems(audit.build_report(), audit.load_policy())
        self.assertEqual(violations, [])

    def test_quality_jobs_run_the_check(self) -> None:
        for name in ("pull-request.yml", "staging.yml", "main.yml"):
            with self.subTest(workflow=name):
                self.assertIn("python3 scripts/quality/audit_reachability.py --check",
                              (_WORKFLOWS / name).read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
