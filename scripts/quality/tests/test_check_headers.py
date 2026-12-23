#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Fixtures for the access-header and include-style checker (T11.1, T11.2, T11.4).
"""Fixtures for ``scripts/quality/check_headers.py``.

Each case builds a synthetic ``src/libs/mne`` in a temporary directory and runs the
checker on it; the sabotage cases (AC-T11.1-1, AC-T11.1-2, a relative include, a wrong
include style) must fail, the clean tree and the real tree must pass.

Run with::

    python3 -m unittest discover -s scripts/quality/tests -v
"""

from __future__ import annotations

import contextlib
import copy
import importlib.util
import io
import json
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

_SCRIPT_PATH = Path(__file__).resolve().parents[1] / "check_headers.py"
sys.path.insert(0, str(_SCRIPT_PATH.parent))
_spec = importlib.util.spec_from_file_location("check_headers", _SCRIPT_PATH)
assert _spec is not None and _spec.loader is not None
checker = importlib.util.module_from_spec(_spec)
sys.modules["check_headers"] = checker
_spec.loader.exec_module(checker)

import include_sections  # noqa: E402

CMAKE_TEMPLATE = """\
project({name} LANGUAGES CXX)

set(HEADERS
{headers}
)

set(PRIVATE_HEADERS
    detail/{stem}_impl.h
)

add_library(${{PROJECT_NAME}} ${{HEADERS}})

foreach(_header ${{HEADERS}})
    get_filename_component(_dir "${{_header}}" DIRECTORY)
    install(FILES "${{CMAKE_CURRENT_SOURCE_DIR}}/${{_header}}"
        DESTINATION include/mne/{directory}/${{_dir}}
        COMPONENT sdk
    )
endforeach()
"""

ACCESS_HEADER = """\
//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     {stem}.h
 * @brief    Access header of mne_{stem}.
 */

#ifndef {guard}
#define {guard}

//=============================================================================================================
// INCLUDES
//=============================================================================================================

{includes}
#endif // {guard}
"""


class HeaderTestCase(unittest.TestCase):
    def setUp(self) -> None:
        author = patch.dict(os.environ, GIT_AUTHOR_NAME="Alex Example", GIT_AUTHOR_EMAIL="alex@example.org")
        author.start()
        self.addCleanup(author.stop)
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.root = Path(self._tmp.name)
        self.libs = self.root / "src" / "libs" / "mne"
        self.libs.mkdir(parents=True)
        self.policy_path = self.root / "header_policy.json"
        self.policy = {"enforced": [], "not_access_headers": {}, "optional": {}, "ceilings": {}}

    def write(self, relative: str, text: str = "#pragma once\n") -> Path:
        path = self.libs / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        return path

    def add_library(self, directory: str, headers: list[str], access: list[str] | None = None) -> None:
        """A library installing ``headers`` and its access header; ``access`` lists the includes of the latter."""
        stem = directory.replace("/", "_")
        listed = [f"{stem}.h", *headers]
        self.write(
            f"{directory}/CMakeLists.txt",
            CMAKE_TEMPLATE.format(
                name=f"mne_{directory.replace('/', '_')}",
                headers="\n".join(f"    {h}" for h in listed),
                stem=stem,
                directory=directory,
            ),
        )
        for header in headers:
            self.write(f"{directory}/{header}")
        self.write(f"{directory}/detail/{stem}_impl.h")
        if access is not None:
            guard = f"{stem.upper()}_H"
            groups: dict[str, list[str]] = {}
            for header in access:
                groups.setdefault(str(Path(header).parent), []).append(header)
            includes = "\n".join("".join(f'#include "{h}"\n' for h in groups[d])
                                 for d in sorted(groups, key=lambda d: (d != ".", d)))
            self.write(f"{directory}/{stem}.h", ACCESS_HEADER.format(stem=stem, guard=guard, includes=includes))

    def run_checker(self, *extra: str) -> tuple[int, str]:
        self.policy_path.write_text(json.dumps(self.policy), encoding="utf-8")
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = checker.main(["--root", str(self.root), "--policy", str(self.policy_path), "--verbose", *extra])
        return status, out.getvalue()

    def clean_tree(self) -> None:
        self.add_library("fiff", ["fiff_global.h", "fiff_tag.h", "io/fiff_stream.h"],
                         access=["fiff_global.h", "fiff_tag.h", "io/fiff_stream.h"])
        self.add_library("inv", ["inv_global.h", "inv_operator.h", "sub/inv_part.h"])
        self.write("inv/inv_operator.cpp", '#include "inv_operator.h"\n#include <mne/fiff/fiff_tag.h>\n#include <vector>\n')
        self.write("inv/sub/inv_part.cpp", '#include "inv_part.h"\n#include <mne/inv/inv_global.h>\n')
        self.policy["enforced"] = ["mne_fiff"]


class TestPublicHeaders(HeaderTestCase):
    def test_public_headers_come_from_the_install_list(self) -> None:
        self.clean_tree()
        libraries = checker.discover_libraries(self.libs)
        self.assertEqual(["fiff.h", "fiff_global.h", "fiff_tag.h", "io/fiff_stream.h"], libraries["fiff"].public)

    def test_direct_install_files_is_read(self) -> None:
        self.write("ml/CMakeLists.txt", "project(mne_ml)\ninstall(FILES ml.h ml_model.h DESTINATION include/mne/ml)\n"
                                        "install(FILES libort.so DESTINATION lib)\n")
        self.assertEqual(["ml.h", "ml_model.h"], checker.discover_libraries(self.libs)["ml"].public)

    def test_private_headers_are_recognised(self) -> None:
        for private in ("detail/a.h", "a_p.h", "backends/onnx/a.h"):
            self.assertTrue(checker.is_private(private), private)
        self.assertFalse(checker.is_private("figures/a.h"))


class TestCleanTree(HeaderTestCase):
    def test_clean_tree_passes(self) -> None:
        self.clean_tree()
        status, output = self.run_checker()
        self.assertEqual(0, status, output)


class TestCompleteness(HeaderTestCase):
    def test_new_public_header_without_access_header_update_fails_and_fix_repairs_it(self) -> None:
        """AC-T11.1-1."""
        self.clean_tree()
        cmake = self.libs / "fiff" / "CMakeLists.txt"
        cmake.write_text(cmake.read_text(encoding="utf-8").replace("    fiff_tag.h\n", "    fiff_tag.h\n    fiff_dir.h\n"),
                         encoding="utf-8")
        self.write("fiff/fiff_dir.h")

        status, output = self.run_checker()
        self.assertEqual(1, status, output)
        self.assertIn("misses the public header fiff_dir.h", output)

        status, output = self.run_checker("--fix")
        self.assertEqual(0, status, output)
        text = (self.libs / "fiff" / "fiff.h").read_text(encoding="utf-8")
        self.assertIn('#include "fiff_dir.h"', text)
        self.assertIn("@file     fiff.h", text)
        self.assertIn("#ifndef FIFF_H", text)
        self.assertEqual([], include_sections.check(text))
        root = text.index('#include "fiff_dir.h"')
        self.assertLess(root, text.index('#include "io/fiff_stream.h"'), "root headers come before subdirectories")
        self.assertEqual(0, self.run_checker()[0])

    def test_private_header_in_access_header_fails(self) -> None:
        self.clean_tree()
        path = self.libs / "fiff" / "fiff.h"
        path.write_text(path.read_text(encoding="utf-8").replace(
            '#include "fiff_tag.h"', '#include "fiff_tag.h"\n#include "detail/fiff_impl.h"'), encoding="utf-8")
        status, output = self.run_checker()
        self.assertEqual(1, status)
        self.assertIn("private header detail/fiff_impl.h", output)

    def test_fix_generates_a_missing_access_header(self) -> None:
        self.clean_tree()
        self.policy["enforced"].append("mne_inv")
        self.assertEqual(1, self.run_checker()[0])
        status, output = self.run_checker("--fix")
        self.assertEqual(0, status, output)
        text = (self.libs / "inv" / "inv.h").read_text(encoding="utf-8")
        self.assertIn("@file     inv.h", text)
        self.assertIn("@author   Alex Example <alex@example.org>", text)
        self.assertIn("mne_inv", text)
        self.assertIn('#include "sub/inv_part.h"', text)
        self.assertEqual([], include_sections.check(text))

    def test_missing_author_does_not_create_an_access_header(self) -> None:
        self.clean_tree()
        self.policy["enforced"].append("mne_inv")
        with patch.object(checker, "current_author", side_effect=ValueError("missing user.email")), \
                contextlib.redirect_stderr(io.StringIO()) as error:
            self.assertEqual(1, self.run_checker("--fix")[0])
        self.assertIn("user.email", error.getvalue())
        self.assertFalse((self.libs / "inv" / "inv.h").exists())

    def test_stale_access_header_fails_and_fix_regenerates_it(self) -> None:
        """A complete access header that is not what --fix generates (here: unsorted) is stale."""
        self.clean_tree()
        path = self.libs / "fiff" / "fiff.h"
        text = path.read_text(encoding="utf-8")
        path.write_text(text.replace('#include "fiff_global.h"\n#include "fiff_tag.h"\n',
                                     '#include "fiff_tag.h"\n#include "fiff_global.h"\n'), encoding="utf-8")
        status, output = self.run_checker()
        self.assertEqual(1, status, output)
        self.assertIn("is stale", output)
        status, output = self.run_checker("--fix")
        self.assertEqual(0, status, output)
        self.assertEqual(text, path.read_text(encoding="utf-8"), "--fix keeps the comment block and the guard")

    def test_access_header_of_a_nested_library_is_named_after_the_library(self) -> None:
        self.add_library("acq", ["acq_global.h"])
        self.add_library("acq/fiff", ["acq_fiff_global.h", "fiff_recorder.h"])
        self.policy["enforced"] = ["mne_acq_fiff"]
        status, output = self.run_checker()
        self.assertEqual(1, status, output)
        self.assertIn("src/libs/mne/acq/fiff/acq_fiff.h: access header is missing", output)
        status, output = self.run_checker("--fix")
        self.assertEqual(0, status, output)
        self.assertFalse((self.libs / "acq" / "fiff" / "fiff.h").exists())
        text = (self.libs / "acq" / "fiff" / "acq_fiff.h").read_text(encoding="utf-8")
        self.assertIn("@file     acq_fiff.h", text)
        self.assertIn("#ifndef ACQ_FIFF_ACQ_FIFF_H", text)
        self.assertIn('#include "fiff_recorder.h"', text)

    def test_every_library_must_be_enforced_when_the_policy_requires_it(self) -> None:
        self.clean_tree()
        self.policy["require_every_library"] = True
        status, output = self.run_checker()
        self.assertEqual(1, status, output)
        self.assertIn("mne_inv is not in 'enforced'", output)
        self.policy["enforced"].append("mne_inv")
        self.assertEqual(0, self.run_checker("--fix")[0])

    def test_access_header_that_is_not_installed_fails(self) -> None:
        self.clean_tree()
        cmake = self.libs / "fiff" / "CMakeLists.txt"
        cmake.write_text(cmake.read_text(encoding="utf-8").replace("    fiff.h\n", ""), encoding="utf-8")
        status, output = self.run_checker()
        self.assertEqual(1, status, output)
        self.assertIn("is not installed: add fiff.h to the headers mne_fiff installs", output)

    def test_incomplete_access_header_of_a_reported_library_does_not_fail(self) -> None:
        self.clean_tree()
        self.policy["enforced"] = []
        path = self.libs / "fiff" / "fiff.h"
        path.write_text(path.read_text(encoding="utf-8").replace('#include "fiff_tag.h"\n', ""), encoding="utf-8")
        status, output = self.run_checker("--fix")
        self.assertEqual(0, status, output)
        self.assertIn("incomplete, 1 of 3 public headers missing", output)
        self.assertNotIn("fiff_tag.h", path.read_text(encoding="utf-8"), "--fix leaves reported libraries alone")

    def test_optional_header_may_be_left_out(self) -> None:
        self.clean_tree()
        path = self.libs / "fiff" / "fiff.h"
        path.write_text(path.read_text(encoding="utf-8").replace('#include "fiff_tag.h"\n', ""), encoding="utf-8")
        self.assertEqual(1, self.run_checker()[0])
        self.policy["optional"] = {"mne_fiff": {"fiff_tag.h": "needs Eigen"}}
        self.assertEqual(0, self.run_checker()[0])


class TestIncludes(HeaderTestCase):
    def test_math_adapters_cannot_be_installed_or_reexported(self) -> None:
        self.add_library("math", ["interop/eigen.h", "interop/eigen_io.h", "interop/span.h", "matrix.h"])
        self.write("math/interop/eigen.h", "#include <Eigen/Core>\n")
        self.write("math/interop/eigen_io.h", '#include "eigen.h"\nusing M = Eigen::MatrixXd;\n')
        self.write("math/matrix.h", '#include "private/eigen_bridge.h"\n')
        status, output = self.run_checker()
        self.assertEqual(1, status)
        self.assertIn("eigen: mne_math has 2, ceiling 0", output)
        self.assertIn("interop: mne_math has 4, ceiling 0", output)

    def test_public_eigen_and_interop_are_separate_rules(self) -> None:
        self.add_library("math", ["a.h", "b.h"])
        self.write("math/a.h", "#include <unsupported/Eigen/FFT>\nEigen::VectorXd x;\n")
        self.write("math/b.h", "using M = Eigen::MatrixXd;\n")
        self.write("math/private/map.h", "#include <Eigen/Core>\n")
        self.write("math/solver.cpp", "#include <Eigen/SVD>\n")
        status, output = self.run_checker()
        self.assertEqual(1, status)
        self.assertIn("eigen: mne_math has 2, ceiling 0", output)
        self.policy["ceilings"] = {"eigen": {"mne_math": 1}}
        self.write("math/b.h", "// Eigen::MatrixXd was replaced by a view.\n")
        self.assertEqual(0, self.run_checker()[0])
        self.write("math/b.h", "#include <mne/math/interop/eigen.h>\n")
        status, output = self.run_checker()
        self.assertEqual(1, status)
        self.assertIn("interop: mne_math has 1, ceiling 0", output)

    def test_private_backend_is_not_a_consumer_escape_hatch(self) -> None:
        self.add_library("math", ["matrix.h"])
        self.add_library("core", ["info.h"])
        self.write("math/private/eigen_bridge.h", "#include <Eigen/Core>\n")
        self.write("math/solve.cpp", '#include "private/eigen_bridge.h"\n')
        self.write("core/info.cpp", "// Eigen::MatrixXd\n")
        self.assertEqual(0, self.run_checker()[0])
        self.write("core/info.cpp", "#include <mne/math/private/eigen_bridge.h>\n")
        self.write("core/detail/reader.h", "#include <Eigen/Core>\nEigen::MatrixXd x;\n")
        examples = self.root / "src" / "examples"
        examples.mkdir(exist_ok=True)
        (examples / "client.cpp").write_text("#include <mne/math/interop/eigen.h>\n", encoding="utf-8")
        status, output = self.run_checker()
        self.assertEqual(1, status)
        self.assertIn("interop: mne_core has 1, ceiling 0", output)
        self.assertIn("interop: src/examples has 1, ceiling 0", output)
        self.assertIn("eigen_impl: mne_core has 1, ceiling 0", output)

    def test_access_header_include_from_another_library_fails(self) -> None:
        """AC-T11.1-2: <mne/fiff/fiff.h> in src/libs/mne/inv fails."""
        self.clean_tree()
        self.write("inv/inv_operator.cpp", '#include "inv_operator.h"\n#include <mne/fiff/fiff.h>\n')
        status, output = self.run_checker()
        self.assertEqual(1, status)
        self.assertIn("access header of mne_fiff", output)

    def test_header_listed_as_not_an_access_header_may_be_included(self) -> None:
        self.clean_tree()
        self.write("inv/inv_operator.cpp", '#include "inv_operator.h"\n#include <mne/fiff/fiff.h>\n')
        self.policy["enforced"] = []
        self.policy["not_access_headers"] = {"mne_fiff": "facade class, resolved by T13.3/T13.4 (D18)"}
        self.assertEqual(0, self.run_checker()[0])

    def test_relative_include_fails(self) -> None:
        self.clean_tree()
        self.write("inv/sub/inv_part.cpp", '#include "inv_part.h"\n#include "../inv_global.h"\n')
        status, output = self.run_checker()
        self.assertEqual(1, status)
        self.assertIn('relative include "../inv_global.h"', output)

    def test_quoted_include_across_libraries_fails(self) -> None:
        self.clean_tree()
        self.write("inv/inv_operator.cpp", '#include "inv_operator.h"\n#include "mne/fiff/fiff_tag.h"\n')
        status, output = self.run_checker()
        self.assertEqual(1, status)
        self.assertIn("write <mne/fiff/fiff_tag.h>", output)

    def test_angle_include_within_a_library_fails(self) -> None:
        self.clean_tree()
        self.write("inv/inv_operator.cpp", '#include <mne/inv/inv_operator.h>\n')
        status, output = self.run_checker()
        self.assertEqual(1, status)
        self.assertIn('write "inv_operator.h"', output)

    def test_angle_include_of_a_parent_directory_within_a_library_passes(self) -> None:
        """From inv/sub, quoting inv_global.h would need '../', so <mne/inv/...> is the right style."""
        self.clean_tree()
        status, output = self.run_checker()
        self.assertEqual(0, status, output)

    def test_count_at_the_ceiling_passes_and_above_fails(self) -> None:
        self.clean_tree()
        self.write("inv/sub/inv_part.cpp", '#include "inv_part.h"\n#include "../inv_global.h"\n')
        self.policy["ceilings"] = {"relative": {"mne_inv": 1}}
        self.assertEqual(0, self.run_checker()[0])
        self.write("inv/sub/inv_more.cpp", '#include "../inv_operator.h"\n')
        status, output = self.run_checker()
        self.assertEqual(1, status)
        self.assertIn("relative: mne_inv has 2, ceiling 1", output)

    def test_policy_naming_an_unknown_library_fails(self) -> None:
        self.clean_tree()
        self.policy["ceilings"] = {"style": {"mne_ghost": 1}}
        status, output = self.run_checker()
        self.assertEqual(1, status)
        self.assertIn("'mne_ghost' is not a library", output)

    def test_nested_library_is_its_own_library(self) -> None:
        """acq/fiff includes acq across a library boundary and must use <mne/acq/...>."""
        self.add_library("acq", ["acq_error.h"])
        self.add_library("acq/fiff", ["fiff_recorder.h"])
        self.write("acq/fiff/fiff_recorder.cpp", '#include "fiff_recorder.h"\n#include <mne/acq/acq_error.h>\n')
        self.assertEqual(0, self.run_checker()[0])
        self.write("acq/fiff/fiff_recorder.cpp", '#include "fiff_recorder.h"\n#include "../acq_error.h"\n')
        self.assertEqual(1, self.run_checker()[0])


class TestConsumers(HeaderTestCase):
    """Rule consumer (T11.4): examples, tools and applications include access headers."""

    def setUp(self) -> None:
        super().setUp()
        self.clean_tree()
        self.add_library("viz", ["viz_global.h", "panels/panel_a.h", "panels/panel_b.h"],
                         access=["viz_global.h", "panels/panel_a.h", "panels/panel_b.h"])
        self.policy["enforced"] += ["mne_viz"]
        self.policy["consumers"] = {
            "areas": ["src/examples", "src/apps"],
            "ceilings": {"src/examples": 0, "src/apps": 0},
            "single_class_libraries": ["mne_viz"],
            "single_class_exceptions": {},
        }
        for area in self.policy["consumers"]["areas"]:
            (self.root / area).mkdir(parents=True)

    def consumer(self, relative: str, text: str) -> None:
        path = self.root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def test_access_headers_pass(self) -> None:
        self.consumer("src/examples/ex_a/main.cpp", "#include <mne/fiff/fiff.h>\n#include <mne/viz/viz.h>\n")
        status, output = self.run_checker()
        self.assertEqual(0, status, output)

    def test_specific_header_fails_and_names_the_access_header(self) -> None:
        self.consumer("src/examples/ex_a/main.cpp", '#include <mne/fiff/fiff.h>\n#include "mne/fiff/io/fiff_stream.h"\n')
        status, output = self.run_checker()
        self.assertEqual(1, status, output)
        self.assertIn("src/examples/ex_a/main.cpp:2: <mne/fiff/io/fiff_stream.h> is covered by the access header of "
                      "mne_fiff; write <mne/fiff/fiff.h>", output)
        self.assertIn("consumer: src/examples has 1, ceiling 0", output)

    def test_headers_the_access_header_leaves_out_pass(self) -> None:
        self.write("fiff/fiff_extra.h")  # exists, but not installed
        self.policy["optional"] = {"mne_inv": {"inv_operator.h": "needs Eigen"}}
        self.consumer("src/apps/app/a.cpp", "#include <mne/fiff/detail/fiff_impl.h>\n#include <mne/fiff/fiff_extra.h>\n"
                                            "#include <mne/inv/inv_operator.h>\n#include <QString>\n")
        status, output = self.run_checker()
        self.assertEqual(0, status, output)

    def test_missing_area_fails(self) -> None:
        self.policy["consumers"]["areas"].append("src/tools")
        status, output = self.run_checker()
        self.assertEqual(1, status, output)
        self.assertIn("area src/tools does not exist", output)

    def test_tests_are_not_checked(self) -> None:
        self.consumer("src/tests/test_fiff/test_fiff.cpp", "#include <mne/fiff/fiff_tag.h>\n")
        self.assertEqual(0, self.run_checker()[0])

    def test_count_at_the_ceiling_passes(self) -> None:
        self.consumer("src/apps/app/a.cpp", "#include <mne/fiff/fiff_tag.h>\n")
        self.assertEqual(1, self.run_checker()[0])
        self.policy["consumers"]["ceilings"]["src/apps"] = 1
        self.assertEqual(0, self.run_checker()[0])

    def test_single_class_exception_allows_one_specific_header_of_a_listed_library(self) -> None:
        self.consumer("src/apps/app/a.cpp", "#include <mne/viz/panels/panel_a.h>\n#include <mne/fiff/fiff.h>\n")
        self.assertEqual(1, self.run_checker()[0])
        self.policy["consumers"]["single_class_exceptions"] = {"src/apps/app/a.cpp": "needs one panel"}
        status, output = self.run_checker()
        self.assertEqual(0, status, output)

    def test_single_class_exception_covers_neither_two_classes_nor_other_libraries(self) -> None:
        self.policy["consumers"]["single_class_exceptions"] = {"src/apps/app/a.cpp": "needs one panel"}
        self.consumer("src/apps/app/a.cpp", "#include <mne/viz/panels/panel_a.h>\n#include <mne/viz/panels/panel_b.h>\n"
                                            "#include <mne/fiff/fiff_tag.h>\n")
        status, output = self.run_checker()
        self.assertEqual(1, status, output)
        self.assertIn("consumer: src/apps has 3, ceiling 0", output)

    def test_exception_that_no_longer_applies_fails(self) -> None:
        self.policy["consumers"]["single_class_exceptions"] = {"src/apps/app/a.cpp": "needs one panel"}
        self.consumer("src/apps/app/a.cpp", "#include <mne/viz/viz.h>\n")
        status, output = self.run_checker()
        self.assertEqual(1, status, output)
        self.assertIn("the exception for src/apps/app/a.cpp no longer applies", output)


class TestToolkits(HeaderTestCase):
    """Rule toolkit: SDL3 only through mne_viz_sdl, like Qt only through the viz_qt hosts."""

    def setUp(self) -> None:
        super().setUp()
        self.clean_tree()

    def source(self, relative: str, text: str) -> None:
        path = self.root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def test_the_backend_and_third_party_code_may_use_sdl(self) -> None:
        self.source("src/libs/mne/viz/backends/sdl/host/sdl_host.cpp", "#include <SDL3/SDL.h>\n")
        self.source("src/libs/mne/viz/backends/sdl/CMakeLists.txt",
                    "find_package(SDL3 CONFIG QUIET)\ntarget_link_libraries(mne_viz_sdl PRIVATE SDL3::SDL3)\n")
        self.source("src/3rdparty/sdl/SDL.c", "#include <SDL3/SDL_internal.h>\n")
        self.source("src/examples/ex_sdl/CMakeLists.txt", "# links mne_viz_sdl, never SDL3::SDL3\n"
                                                         "target_link_libraries(ex_sdl PRIVATE mne_viz_sdl)\n")
        status, output = self.run_checker()
        self.assertEqual(0, status, output)
        self.assertIn("toolkit       0  SDL3 0", output)

    def test_an_sdl_include_outside_the_backend_fails(self) -> None:
        self.source("src/examples/ex_sdl/main.cpp", "#include <mne/viz/backends/sdl/viz_sdl.h>\n\n#include <SDL3/SDL_version.h>\n")
        status, output = self.run_checker()
        self.assertEqual(1, status, output)
        self.assertIn("toolkit: src/examples/ex_sdl/main.cpp:3: includes <SDL3/SDL_version.h>; use SDL3 only through "
                      "mne_viz_sdl", output)

    def test_linking_or_finding_sdl_outside_the_backend_fails(self) -> None:
        self.source("src/apps/app/CMakeLists.txt", "project(app)\nfind_package(SDL3 CONFIG REQUIRED)\n"
                                                  "target_link_libraries(app PRIVATE mne_viz_sdl SDL3::SDL3)\n")
        self.source("src/libs/mne/viz/backends/qt/cmake/extra.cmake", "find_package( SDL3 )\n")
        status, output = self.run_checker()
        self.assertEqual(1, status, output)
        self.assertIn("src/apps/app/CMakeLists.txt:2: uses find_package(SDL3", output)
        self.assertIn("src/apps/app/CMakeLists.txt:3: uses SDL3::SDL3", output)
        self.assertIn("src/libs/mne/viz/backends/qt/cmake/extra.cmake:1: uses find_package( SDL3", output)
        self.assertIn("toolkit       3  SDL3 3", output)

    def test_a_public_header_of_the_backend_names_no_sdl_type(self) -> None:
        self.source("src/libs/mne/viz/backends/sdl/CMakeLists.txt",
                    "set(HEADERS\n  host/sdl_host.h\n)\nset(PRIVATE_HEADERS\n  services/sdl_services.h\n)\n"
                    "foreach(_header ${HEADERS})\n"
                    "  install(FILES \"${CMAKE_CURRENT_SOURCE_DIR}/${_header}\" DESTINATION include/mne)\n"
                    "endforeach()\n")
        self.source("src/libs/mne/viz/backends/sdl/host/sdl_host.h",
                    "#pragma once\n// Shows a dialog (SDL_ShowFileDialogWithProperties)\nclass SDLHost {};\n")
        self.source("src/libs/mne/viz/backends/sdl/services/sdl_services.h",
                    "#include <SDL3/SDL.h>\nSDL_Cursor* cursor();\n")
        status, output = self.run_checker()
        self.assertEqual(0, status, output)

        self.source("src/libs/mne/viz/backends/sdl/host/sdl_host.h",
                    "#pragma once\n#include <SDL3/SDL_video.h>\nstruct SDL_Window;\n/* SDL_Window */\n")
        status, output = self.run_checker()
        self.assertEqual(1, status, output)
        self.assertIn("src/libs/mne/viz/backends/sdl/host/sdl_host.h:2: includes <SDL3/SDL_video.h> in a public "
                      "header of mne_viz_sdl", output)
        self.assertIn("src/libs/mne/viz/backends/sdl/host/sdl_host.h:3: names SDL_Window in a public header", output)
        self.assertNotIn("sdl_host.h:4", output)
        self.assertNotIn("sdl_services.h", output)

    def test_the_white_box_test_of_the_backend_is_an_exception(self) -> None:
        self.source("src/tests/test_viz_sdl/test_viz_sdl.cpp", "#include <SDL3/SDL.h>\n")
        self.source("src/tests/test_viz_sdl/CMakeLists.txt", "target_link_libraries(test_viz_sdl PRIVATE SDL3::SDL3)\n")
        status, output = self.run_checker()
        self.assertEqual(0, status, output)

    def test_an_exception_that_no_longer_applies_fails(self) -> None:
        self.source("src/tests/test_viz_sdl/test_viz_sdl.cpp", "#include <mne/viz/backends/sdl/viz_sdl.h>\n")
        status, output = self.run_checker()
        self.assertEqual(1, status, output)
        self.assertIn("the SDL3 exception for src/tests/test_viz_sdl no longer applies", output)


class TestToolkitFreeZones(HeaderTestCase):
    """Rule toolkit, the other way round: the SDL backend, its shader generator and CI workflow never mention Qt."""

    def setUp(self) -> None:
        super().setUp()
        self.clean_tree()

    def source(self, relative: str, text: str) -> None:
        path = self.root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def test_the_sdl_side_without_qt_passes(self) -> None:
        self.source("src/libs/mne/viz/backends/sdl/host/sdl_host.cpp", "// Quits the event loop; quality matters\n#include <SDL3/SDL.h>\n")
        self.source("scripts/viz/generate_sdl_shaders.py", "# compiles with glslang and SDL_shadercross\n")
        status, output = self.run_checker()
        self.assertEqual(0, status, output)
        self.assertIn("toolkit       0  SDL3 0, Qt 0", output)

    def test_a_mention_of_qt_on_the_sdl_side_fails(self) -> None:
        self.source("src/libs/mne/viz/backends/sdl/renderer/sdl_gpu_renderer.h", "// The counterpart of the QRhi renderer\n")
        self.source("scripts/viz/generate_sdl_shaders.py", "import os\nQSB = os.environ.get('qsb')\n")
        self.source(".github/workflows/_reusable-sdl-shaders.yml", "steps:\n  - run: echo Qt6\n")
        status, output = self.run_checker()
        self.assertEqual(1, status, output)
        self.assertIn("toolkit: src/libs/mne/viz/backends/sdl/renderer/sdl_gpu_renderer.h:1: mentions 'QRhi'", output)
        self.assertIn("toolkit: scripts/viz/generate_sdl_shaders.py:2: mentions 'qsb'", output)
        self.assertIn("toolkit: .github/workflows/_reusable-sdl-shaders.yml:2: mentions 'Qt6'", output)

    def test_the_zones_exist_in_the_repository(self) -> None:
        for zone in checker.TOOLKIT_FREE_ZONES:
            for relative in zone.paths:
                self.assertTrue((checker.REPO_ROOT / relative).exists(), relative)


class TestShippedTree(unittest.TestCase):
    def test_current_tree_passes(self) -> None:
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = checker.main([])
        self.assertEqual(0, status, out.getvalue())

    def test_report_is_deterministic(self) -> None:
        policy = checker.load_policy(checker.POLICY_FILE)
        first = checker.build_report(checker.REPO_ROOT, copy.deepcopy(policy))
        second = checker.build_report(checker.REPO_ROOT, copy.deepcopy(policy))
        self.assertEqual([f.as_dict() for f in first["findings"]], [f.as_dict() for f in second["findings"]])
        self.assertEqual(first["counts"], second["counts"])


if __name__ == "__main__":
    unittest.main()
