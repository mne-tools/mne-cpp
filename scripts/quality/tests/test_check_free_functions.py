#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Fixtures for the snake-case check of public free functions (D19, T13.6).
"""Fixtures for ``check_free_functions.py``."""

from __future__ import annotations

import contextlib
import importlib.util
import io
import sys
import tempfile
import unittest
from pathlib import Path

_QUALITY_DIR = Path(__file__).resolve().parent.parent


def _load(name: str):
    spec = importlib.util.spec_from_file_location(name, _QUALITY_DIR / f"{name}.py")
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


ff = _load("check_free_functions")

_CMAKE = """project(mne_demo)
set(HEADERS demo.h)
set(PRIVATE_HEADERS private.h)
add_library(${PROJECT_NAME} ${HEADERS} ${PRIVATE_HEADERS})
foreach(_header ${HEADERS})
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/${_header}" DESTINATION include/mne/demo COMPONENT sdk)
endforeach()
"""


class TestCheckFreeFunctions(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name)
        self.libs = self.root / "src" / "libs" / "mne"
        (self.libs / "demo").mkdir(parents=True)
        (self.libs / "demo" / "CMakeLists.txt").write_text(_CMAKE, encoding="utf-8")
        (self.libs / "demo" / "private.h").write_text("namespace mne {\nint privateHelper();\n}\n", encoding="utf-8")

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def run_check(self, header: str) -> tuple[int, str]:
        (self.libs / "demo" / "demo.h").write_text(header, encoding="utf-8")
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(io.StringIO()):
            code = ff.main(["--libs-dir", str(self.libs), "--root", str(self.root)])
        return code, out.getvalue()

    def test_camel_case_free_function_fails(self) -> None:
        code, out = self.run_check("namespace mne {\nMNE_EXPORT int registerBrainAmpScheme();\n}\n")
        self.assertEqual(code, 1)
        self.assertIn("src/libs/mne/demo/demo.h:2: registerBrainAmpScheme", out)

    def test_all_caps_free_function_fails(self) -> None:
        code, out = self.run_check("namespace mne {\ninline constexpr bool FWD_IS_MEG_COIL(int x) { return x != 0; }\n}\n")
        self.assertEqual(code, 1)
        self.assertIn("FWD_IS_MEG_COIL", out)

    def test_camel_case_template_in_nested_namespace_fails(self) -> None:
        code, out = self.run_check("namespace mne::viz::qt {\ntemplate <typename T>\nT toEigen(const T& v);\n}\n")
        self.assertEqual(code, 1)
        self.assertIn("toEigen", out)

    def test_snake_case_free_functions_pass(self) -> None:
        code, out = self.run_check(
            "namespace mne {\nMNE_EXPORT int register_brainamp_scheme();\n"
            "template <typename T>\nT to_eigen(const T& v);\nint read_raw_fif(const char* path);\n}\n")
        self.assertEqual(code, 0, out)

    def test_members_operators_macros_and_detail_are_not_checked(self) -> None:
        code, out = self.run_check(
            "namespace mne {\n"
            "class Raw {\npublic:\n    int readSegment();\n    static Raw fromFile();\n};\n"
            "int Raw::readSegment() { return 0; }\n"
            "bool operator==(const Raw& a, const Raw& b);\n"
            "inline std::size_t qHash(const Raw& r, std::size_t seed = 0);\n"
            "namespace detail {\nint camelHelper();\n}\n"
            "namespace {\nint anotherHelper() { return 1; }\n}\n"
            "}\n"
            "Q_DECLARE_METATYPE(mne::Raw)\n")
        self.assertEqual(code, 0, out)

    def test_variables_initialised_from_literals_are_not_functions(self) -> None:
        code, out = self.run_check(
            "namespace mne {\nconst static Eigen::MatrixXi defaultMatrixXi(0, 0);\n"
            "const static Eigen::MatrixX3i defaultTris(0, 3);\n}\n")
        self.assertEqual(code, 0, out)

    def test_headers_that_are_not_installed_are_not_checked(self) -> None:
        code, out = self.run_check("namespace mne {\nint read_raw();\n}\n")
        self.assertEqual(code, 0, out)
        self.assertIn("1 installed headers", out)

    def test_no_installed_header_is_an_error(self) -> None:
        (self.libs / "demo" / "CMakeLists.txt").write_text("project(mne_demo)\nadd_library(mne_demo a.cpp)\n",
                                                           encoding="utf-8")
        code, _ = self.run_check("namespace mne {\nint read_raw();\n}\n")
        self.assertEqual(code, 2)

    def test_repository_is_clean(self) -> None:
        offenders, count = ff.check(ff.cpp_declarations.LIBS_DIR / "mne", ff.cpp_declarations.REPO_ROOT)
        self.assertGreater(count, 0)
        self.assertEqual([f"{o.header}:{o.line}: {o.name}" for o in offenders], [])


if __name__ == "__main__":
    unittest.main()
