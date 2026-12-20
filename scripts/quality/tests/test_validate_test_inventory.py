#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    2.4.0
# @date     July, 2026
#
#
# @brief    Fixtures proving the test-inventory validator rejects what it claims to reject.
"""Fixtures for ``scripts/quality/validate_test_inventory.py``.

A validator nobody has tried to fool is a validator nobody should trust, so each
check here is fed a synthetic tree that violates exactly one invariant and is
asserted to produce exactly that finding code.  The trees are built in a
temporary directory; the real ``src/tests`` is never touched.

Run with::

    python3 -m unittest discover -s scripts/quality/tests -v
"""

from __future__ import annotations

import datetime
import importlib.util
import json
import sys
import tempfile
import unittest
from pathlib import Path

_THIS_DIR = Path(__file__).resolve().parent
_VALIDATOR_PATH = _THIS_DIR.parent / "validate_test_inventory.py"

_spec = importlib.util.spec_from_file_location("validate_test_inventory", _VALIDATOR_PATH)
assert _spec is not None and _spec.loader is not None
vti = importlib.util.module_from_spec(_spec)
sys.modules["validate_test_inventory"] = vti
_spec.loader.exec_module(vti)


# --------------------------------------------------------------------------------------------------------
# Fixture construction
# --------------------------------------------------------------------------------------------------------

LEAF_TEMPLATE = """\
cmake_minimum_required(VERSION 3.14)
project({name} LANGUAGES CXX)

add_executable({name} {name}.cpp)
{extra}
"""

DEFAULT_POLICY = {
    "allowed_labels": ["unit", "integration", "parity", "example", "gui", "slow", "requires-data"],
    "timeout_seconds": {"min": 5, "max": 3600},
    "unregistered": {},
    "ratchet": {"max_tests_without_labels": 100, "max_tests_without_timeout": 100, "max_placeholder_assertions": 100},
    "quarantine": [],
}

ADD_TEST = "add_test(NAME ${PROJECT_NAME} COMMAND ${PROJECT_NAME})"


class InventoryFixture:
    """A throwaway ``src/tests`` built to break one rule at a time."""

    def __init__(self, root: Path) -> None:
        self.root = root
        self.testframes = root / "src" / "tests"
        self.testframes.mkdir(parents=True)
        self._registered: list[str] = []

    def add_test_dir(self, name: str, *, extra: str = ADD_TEST, register: bool = True) -> None:
        directory = self.testframes / name
        directory.mkdir()
        (directory / "CMakeLists.txt").write_text(
            LEAF_TEMPLATE.format(name=name, extra=extra), encoding="utf-8"
        )
        if register:
            self._registered.append(name)

    def register_only(self, name: str) -> None:
        """Name a directory in the root file without creating it."""
        self._registered.append(name)

    def write_root(self) -> None:
        lines = ["set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${BINARY_OUTPUT_DIRECTORY}/tests)", ""]
        lines += [f"add_subdirectory({name})" for name in self._registered]
        (self.testframes / "CMakeLists.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")

    def collect(self):
        self.write_root()
        return vti.collect_inventory(self.testframes, self.testframes / "CMakeLists.txt")


class ValidatorTestCase(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.root = Path(self._tmp.name)
        self.fixture = InventoryFixture(self.root)
        self.policy = json.loads(json.dumps(DEFAULT_POLICY))

    @staticmethod
    def codes(findings) -> list[str]:
        return [f.code for f in findings]

    def write_registry(self, payload: object) -> Path:
        path = self.root / "api_registry.json"
        path.write_text(json.dumps(payload), encoding="utf-8")
        return path


# --------------------------------------------------------------------------------------------------------
# Deleting add_test() or using an unknown label fails validation
# --------------------------------------------------------------------------------------------------------


class TestAddTestRegistration(ValidatorTestCase):
    def test_missing_add_test_is_an_error(self) -> None:
        self.fixture.add_test_dir("test_alpha", extra="")
        entries, _ = self.fixture.collect()
        self.assertIn("TI010", self.codes(vti.check_add_test(entries)))

    def test_present_add_test_passes(self) -> None:
        self.fixture.add_test_dir("test_alpha")
        entries, _ = self.fixture.collect()
        self.assertEqual([], vti.check_add_test(entries))

    def test_multiline_add_test_is_recognised(self) -> None:
        self.fixture.add_test_dir(
            "test_alpha",
            extra="add_test(\n    NAME ${PROJECT_NAME}\n    COMMAND ${PROJECT_NAME}\n)",
        )
        entries, _ = self.fixture.collect()
        self.assertTrue(entries["test_alpha"].has_add_test)
        self.assertEqual([], vti.check_add_test(entries))

    def test_commented_out_add_test_does_not_count(self) -> None:
        self.fixture.add_test_dir("test_alpha", extra="# add_test(NAME x COMMAND x)")
        entries, _ = self.fixture.collect()
        self.assertFalse(entries["test_alpha"].has_add_test)
        self.assertIn("TI010", self.codes(vti.check_add_test(entries)))

    def test_hash_inside_a_quoted_string_is_not_a_comment(self) -> None:
        self.fixture.add_test_dir(
            "test_alpha",
            extra='set_tests_properties(x PROPERTIES ENVIRONMENT "TAG=a#b")\n' + ADD_TEST,
        )
        entries, _ = self.fixture.collect()
        self.assertTrue(entries["test_alpha"].has_add_test)


class TestMneAddTest(ValidatorTestCase):
    def test_helper_call_counts_as_registration_with_metadata(self) -> None:
        self.fixture.add_test_dir(
            "test_alpha",
            extra=(
                "mne_add_test(${PROJECT_NAME}\n"
                '    LABELS unit "gui"\n'
                "    TIMEOUT 300\n"
                "    ENVIRONMENT QT_QPA_PLATFORM=offscreen\n"
                "    REQUIRES_DATA mne-cpp-test-data/MEG/sample/raw.fif)"
            ),
        )
        entries, _ = self.fixture.collect()
        entry = entries["test_alpha"]
        self.assertTrue(entry.has_add_test)
        self.assertEqual(["${PROJECT_NAME}"], entry.add_test_names)
        self.assertEqual(["gui", "requires-data", "unit"], entry.labels)
        self.assertEqual(300, entry.timeout)
        self.assertEqual([], vti.check_add_test(entries))
        findings, actual = vti.check_ratchets(entries, self.policy)
        self.assertEqual({"max_tests_without_labels": 0, "max_tests_without_timeout": 0, "max_placeholder_assertions": 0}, actual)

    def test_helper_labels_are_checked_against_the_vocabulary(self) -> None:
        self.fixture.add_test_dir("test_alpha", extra="mne_add_test(${PROJECT_NAME} LABELS banana TIMEOUT 60)")
        entries, _ = self.fixture.collect()
        self.assertIn("TI030", self.codes(vti.check_labels(entries, self.policy)))

    def test_helper_timeout_is_checked_against_the_band(self) -> None:
        self.fixture.add_test_dir("test_alpha", extra="mne_add_test(${PROJECT_NAME} LABELS unit TIMEOUT 2)")
        entries, _ = self.fixture.collect()
        self.assertIn("TI040", self.codes(vti.check_timeouts(entries, self.policy)))

    def test_skip_args_do_not_leak_into_labels(self) -> None:
        self.fixture.add_test_dir(
            "test_alpha",
            extra=(
                "mne_add_test(${PROJECT_NAME} LABELS unit TIMEOUT 60 "
                'PLATFORMS Linux SKIP_REASON "needs (FreeSurfer) tools")'
            ),
        )
        entries, _ = self.fixture.collect()
        self.assertEqual(["unit"], entries["test_alpha"].labels)
        self.assertEqual(60, entries["test_alpha"].timeout)


class TestApplicationTargets(ValidatorTestCase):
    """Tests built on application or tool targets must skip themselves in a build without applications."""

    APP = {"mne_studio_core"}
    LINK = "target_link_libraries(${PROJECT_NAME} PRIVATE mne_fiff mne_studio_core)\n"

    def check(self, extra: str, *, guarded: bool = False) -> list[str]:
        self.fixture.add_test_dir("test_alpha", extra=extra)
        entries, _ = self.fixture.collect()
        entries["test_alpha"].guarded_in_root = guarded
        return self.codes(vti.check_application_targets(entries, self.APP))

    def test_unguarded_link_to_an_application_target_fails(self) -> None:
        self.assertEqual(["TI015"], self.check(self.LINK + "mne_add_test(${PROJECT_NAME} LABELS unit TIMEOUT 60)"))

    def test_generator_expression_naming_an_application_target_fails(self) -> None:
        self.assertEqual(["TI015"], self.check(
            "mne_add_test(${PROJECT_NAME} LABELS unit TIMEOUT 60)\n"
            "set_tests_properties(${PROJECT_NAME} PROPERTIES ENVIRONMENT PATH=$<TARGET_FILE_DIR:mne_studio_core>)"))

    def test_required_target_without_early_return_fails(self) -> None:
        self.assertEqual(["TI015"], self.check(
            self.LINK + "mne_add_test(${PROJECT_NAME} LABELS unit TIMEOUT 60 REQUIRES_TARGETS mne_studio_core)"))

    def test_required_target_with_early_return_passes(self) -> None:
        self.assertEqual([], self.check(
            "mne_add_test(${PROJECT_NAME} LABELS unit TIMEOUT 60 REQUIRES_TARGETS mne_studio_core)\n"
            "if(MNE_TEST_SKIPPED)\n    return()\nendif()\n" + self.LINK))

    def test_use_inside_if_target_passes(self) -> None:
        self.assertEqual([], self.check(
            "mne_add_test(${PROJECT_NAME} LABELS unit TIMEOUT 60)\n"
            "if(TARGET mne_studio_core)\n    add_dependencies(${PROJECT_NAME} mne_studio_core)\nendif()"))

    def test_list_walked_under_if_target_passes(self) -> None:
        self.assertEqual([], self.check(
            "mne_add_test(${PROJECT_NAME} LABELS unit TIMEOUT 60)\n"
            "set(TOOLS mne_studio_core)\nforeach(TOOL IN LISTS TOOLS)\n"
            "    if(TARGET ${TOOL})\n        add_dependencies(${PROJECT_NAME} ${TOOL})\n    endif()\nendforeach()"))

    def test_source_path_through_an_application_directory_passes(self) -> None:
        self.assertEqual([], self.check(
            "target_sources(${PROJECT_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/src/apps/mne_studio_core/a.cpp)\n"
            "mne_add_test(${PROJECT_NAME} LABELS unit TIMEOUT 60)"))

    def test_test_added_inside_an_if_in_the_root_passes(self) -> None:
        self.assertEqual([], self.check(self.LINK + "mne_add_test(${PROJECT_NAME} LABELS unit TIMEOUT 60)",
                                        guarded=True))

    def test_root_if_blocks_are_read(self) -> None:
        root = self.fixture.testframes / "CMakeLists.txt"
        root.write_text("add_subdirectory(test_a)\nif(BUILD_X)\n  add_subdirectory(test_b)\nendif()\n",
                        encoding="utf-8")
        self.assertEqual({"test_b"}, vti.parse_guarded_directories(root))

    def test_application_and_tool_targets_are_collected(self) -> None:
        src = self.root / "src"
        (src / "apps" / "app").mkdir(parents=True)
        (src / "apps" / "app" / "CMakeLists.txt").write_text(
            "project(mne_app)\nqt_add_executable(${PROJECT_NAME} main.cpp)\nadd_library(app_core STATIC a.cpp)\n",
            encoding="utf-8")
        (src / "tools" / "t").mkdir(parents=True)
        (src / "tools" / "t" / "CMakeLists.txt").write_text("add_executable(mne_tool main.cpp)\n", encoding="utf-8")
        self.assertEqual({"mne_app", "app_core", "mne_tool"}, vti.application_targets(src))


class TestExampleApplicationTargets(ValidatorTestCase):
    def write_example(self, body: str) -> Path:
        examples = self.root / "src" / "examples"
        (examples / "ex_alpha").mkdir(parents=True)
        (examples / "ex_alpha" / "CMakeLists.txt").write_text(
            "project(ex_alpha)\nadd_executable(ex_alpha main.cpp)\n" + body, encoding="utf-8")
        return examples

    def test_example_linking_an_application_target_fails(self) -> None:
        examples = self.write_example("target_link_libraries(ex_alpha PRIVATE mne_fiff mne_studio_core)\n")
        self.assertEqual(["TI016"], self.codes(vti.check_example_application_targets(examples, {"mne_studio_core"})))

    def test_example_using_libraries_only_passes(self) -> None:
        examples = self.write_example("target_link_libraries(ex_alpha PRIVATE mne_fiff)\n")
        self.assertEqual([], vti.check_example_application_targets(examples, {"mne_studio_core"}))


class TestDocShotsGuard(unittest.TestCase):
    """doc_shots links the application cores; doc/CMakeLists.txt adds it only where they are built."""

    def test_every_application_target_doc_shots_links_guards_its_subdirectory(self) -> None:
        repo = _THIS_DIR.parents[2]
        app_targets = vti.application_targets(repo / "src")
        shots = vti.strip_cmake_comments((repo / "doc" / "tools" / "doc_shots" / "CMakeLists.txt").read_text())
        linked = set(vti._WORD_RE.findall(vti._IF_TARGET_BLOCK_RE.sub("", shots))) & app_targets
        guard = vti.strip_cmake_comments((repo / "doc" / "CMakeLists.txt").read_text())
        guard = guard[:guard.index("add_subdirectory(tools/doc_shots)")]
        self.assertIn("if(NOT TARGET ${", guard)
        self.assertEqual(sorted(linked - set(vti._WORD_RE.findall(guard))), [])


class TestLabels(ValidatorTestCase):
    def _with_labels(self, labels: str) -> dict:
        self.fixture.add_test_dir(
            "test_alpha",
            extra=f'{ADD_TEST}\nset_tests_properties(${{PROJECT_NAME}} PROPERTIES LABELS "{labels}")',
        )
        entries, _ = self.fixture.collect()
        return entries

    def test_unknown_label_is_an_error(self) -> None:
        entries = self._with_labels("unit;banana")
        self.assertIn("TI030", self.codes(vti.check_labels(entries, self.policy)))

    def test_allowed_labels_pass(self) -> None:
        entries = self._with_labels("unit;slow;requires-data")
        self.assertEqual(["requires-data", "slow", "unit"], entries["test_alpha"].labels)
        self.assertEqual([], vti.check_labels(entries, self.policy))


# --------------------------------------------------------------------------------------------------------
# Registry references resolve to a registered test
# --------------------------------------------------------------------------------------------------------


class TestRegistryReferences(ValidatorTestCase):
    def test_reference_to_running_test_passes(self) -> None:
        self.fixture.add_test_dir("test_alpha")
        entries, _ = self.fixture.collect()
        registry = self.write_registry({"classes": [{"name": "A", "test": "test_alpha"}]})
        self.assertEqual([], vti.check_registry_references(entries, registry))

    def test_reference_to_unknown_test_is_an_error(self) -> None:
        self.fixture.add_test_dir("test_alpha")
        entries, _ = self.fixture.collect()
        registry = self.write_registry({"classes": [{"name": "A", "test": "test_ghost"}]})
        findings = vti.check_registry_references(entries, registry)
        self.assertIn("TI062", self.codes(findings))
        self.assertIn("no such directory", findings[0].message)

    def test_reference_to_unregistered_test_is_an_error(self) -> None:
        self.fixture.add_test_dir("test_alpha", register=False)
        entries, _ = self.fixture.collect()
        registry = self.write_registry({"classes": [{"name": "A", "test": "test_alpha"}]})
        findings = vti.check_registry_references(entries, registry)
        self.assertIn("TI062", self.codes(findings))
        self.assertIn("not registered", findings[0].message)

    def test_reference_to_test_without_add_test_is_an_error(self) -> None:
        self.fixture.add_test_dir("test_alpha", extra="")
        entries, _ = self.fixture.collect()
        registry = self.write_registry({"classes": [{"name": "A", "test": "test_alpha"}]})
        findings = vti.check_registry_references(entries, registry)
        self.assertIn("TI062", self.codes(findings))
        self.assertIn("never calls add_test", findings[0].message)

    def test_nested_and_null_references_are_handled(self) -> None:
        self.fixture.add_test_dir("test_alpha")
        entries, _ = self.fixture.collect()
        registry = self.write_registry(
            {
                "modules": {"fiff": {"classes": [{"test": "test_alpha"}, {"test": None}]}},
                "classes": [{"methods": [{"test": "test_alpha"}]}],
            }
        )
        self.assertEqual([], vti.check_registry_references(entries, registry))


# --------------------------------------------------------------------------------------------------------
# Quarantine requires issue/owner/expiry
# --------------------------------------------------------------------------------------------------------


class TestQuarantine(ValidatorTestCase):
    TODAY = datetime.date(2026, 7, 1)

    def _entries(self) -> dict:
        self.fixture.add_test_dir("test_alpha")
        entries, _ = self.fixture.collect()
        return entries

    def _check(self, entry: dict) -> list[str]:
        self.policy["quarantine"] = [entry]
        return self.codes(vti.check_quarantine(self._entries(), self.policy, self.TODAY))

    def test_complete_entry_passes(self) -> None:
        self.assertEqual(
            [],
            self._check(
                {
                    "test": "test_alpha",
                    "owner": "A Maintainer <a@example.org>",
                    "issue": "https://example.org/issues/1",
                    "expires": "2026-12-31",
                    "reason": "upstream driver regression",
                }
            ),
        )

    def test_missing_owner_is_an_error(self) -> None:
        codes = self._check(
            {
                "test": "test_alpha",
                "issue": "https://example.org/issues/1",
                "expires": "2026-12-31",
                "reason": "r",
            }
        )
        self.assertIn("TI071", codes)

    def test_missing_issue_is_an_error(self) -> None:
        codes = self._check(
            {"test": "test_alpha", "owner": "o", "expires": "2026-12-31", "reason": "r"}
        )
        self.assertIn("TI071", codes)

    def test_missing_expiry_is_an_error(self) -> None:
        codes = self._check(
            {"test": "test_alpha", "owner": "o", "issue": "i", "reason": "r"}
        )
        self.assertIn("TI071", codes)

    def test_expired_quarantine_is_an_error(self) -> None:
        codes = self._check(
            {
                "test": "test_alpha",
                "owner": "o",
                "issue": "i",
                "expires": "2026-06-30",
                "reason": "r",
            }
        )
        self.assertIn("TI075", codes)

    def test_imminent_expiry_warns(self) -> None:
        findings = vti.check_quarantine(
            self._entries(),
            {
                "quarantine": [
                    {
                        "test": "test_alpha",
                        "owner": "o",
                        "issue": "i",
                        "expires": "2026-07-07",
                        "reason": "r",
                    }
                ]
            },
            self.TODAY,
        )
        self.assertEqual(["TI076"], self.codes(findings))
        self.assertEqual("warning", findings[0].severity)

    def test_malformed_date_is_an_error(self) -> None:
        codes = self._check(
            {
                "test": "test_alpha",
                "owner": "o",
                "issue": "i",
                "expires": "31.12.2026",
                "reason": "r",
            }
        )
        self.assertIn("TI074", codes)

    def test_quarantining_an_unknown_test_is_an_error(self) -> None:
        codes = self._check(
            {
                "test": "test_ghost",
                "owner": "o",
                "issue": "i",
                "expires": "2026-12-31",
                "reason": "r",
            }
        )
        self.assertIn("TI073", codes)


# --------------------------------------------------------------------------------------------------------
# Registration, naming, output directories and bounds
# --------------------------------------------------------------------------------------------------------


class TestRegistration(ValidatorTestCase):
    def test_unregistered_directory_is_an_error(self) -> None:
        self.fixture.add_test_dir("test_alpha", register=False)
        entries, missing = self.fixture.collect()
        self.assertIn("TI003", self.codes(vti.check_registration(entries, missing, self.policy)))

    def test_unregistered_directory_with_recorded_reason_passes(self) -> None:
        self.fixture.add_test_dir("test_alpha", register=False)
        entries, missing = self.fixture.collect()
        self.policy["unregistered"] = {"test_alpha": "standalone demo, not a CTest case"}
        self.assertEqual([], vti.check_registration(entries, missing, self.policy))

    def test_stale_excuse_for_a_registered_test_is_an_error(self) -> None:
        self.fixture.add_test_dir("test_alpha")
        entries, missing = self.fixture.collect()
        self.policy["unregistered"] = {"test_alpha": "no longer true"}
        self.assertIn("TI002", self.codes(vti.check_registration(entries, missing, self.policy)))

    def test_excuse_for_a_deleted_directory_is_an_error(self) -> None:
        entries, missing = self.fixture.collect()
        self.policy["unregistered"] = {"test_gone": "deleted last release"}
        self.assertIn("TI004", self.codes(vti.check_registration(entries, missing, self.policy)))

    def test_registering_a_missing_directory_is_an_error(self) -> None:
        self.fixture.register_only("test_absent")
        entries, missing = self.fixture.collect()
        self.assertEqual(["test_absent"], missing)
        self.assertIn("TI001", self.codes(vti.check_registration(entries, missing, self.policy)))


class TestOutputDirectoryOverride(ValidatorTestCase):
    def test_output_directory_override_is_an_error(self) -> None:
        self.fixture.add_test_dir(
            "test_alpha",
            extra=(
                "set_target_properties(${PROJECT_NAME} PROPERTIES\n"
                '    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/../../out/tests")\n' + ADD_TEST
            ),
        )
        entries, _ = self.fixture.collect()
        self.assertIn("TI011", self.codes(vti.check_output_directory_overrides(entries)))

    def test_inherited_output_directory_passes(self) -> None:
        self.fixture.add_test_dir(
            "test_alpha",
            extra='set_target_properties(${PROJECT_NAME} PROPERTIES FOLDER "tests")\n' + ADD_TEST,
        )
        entries, _ = self.fixture.collect()
        self.assertEqual([], vti.check_output_directory_overrides(entries))


class TestSharedScratchFiles(ValidatorTestCase):
    def write_source(self, body: str) -> None:
        self.fixture.add_test_dir("test_alpha")
        (self.fixture.testframes / "test_alpha" / "test_alpha.cpp").write_text(body, encoding="utf-8")

    def test_fixed_name_in_the_temp_directory_is_an_error(self) -> None:
        self.write_source('QString f = QDir::tempPath() + "/test_roundtrip.fif";\n')
        entries, _ = self.fixture.collect()
        self.assertIn("TI014", self.codes(vti.check_shared_scratch_files(entries)))

    def test_fixed_output_prefix_in_the_temp_directory_is_an_error(self) -> None:
        self.write_source('QString stcPrefix = QDir::tempPath() + "/test_pipeline_mne";\n')
        entries, _ = self.fixture.collect()
        self.assertIn("TI014", self.codes(vti.check_shared_scratch_files(entries)))

    def test_fixed_name_next_to_the_binary_is_an_error(self) -> None:
        self.write_source('QString f = QCoreApplication::applicationDirPath() + "/test_tmp.stc";\n')
        entries, _ = self.fixture.collect()
        self.assertIn("TI014", self.codes(vti.check_shared_scratch_files(entries)))

    def test_fixed_name_in_the_std_temp_directory_is_an_error(self) -> None:
        self.write_source('const auto f = std::filesystem::temp_directory_path() / "test_roundtrip.fif";\n')
        entries, _ = self.fixture.collect()
        self.assertIn("TI014", self.codes(vti.check_shared_scratch_files(entries)))

    def test_fixed_name_next_to_the_binary_in_the_std_spelling_is_an_error(self) -> None:
        self.write_source('const auto f = mne::executable_dir() / "test_tmp.stc";\n')
        entries, _ = self.fixture.collect()
        self.assertIn("TI014", self.codes(vti.check_shared_scratch_files(entries)))

    def test_private_scratch_directory_passes(self) -> None:
        self.write_source(
            "QTemporaryDir dir;\n"
            'QString f = dir.filePath("roundtrip.fif");\n'
            'QTemporaryFile t(QDir::tempPath() + "/tst_XXXXXX.mne");\n'
            'QString data = QCoreApplication::applicationDirPath() + "/../resources/data";\n'
            'QString tool = QCoreApplication::applicationDirPath() + "/mne_anonymize";\n'
            'const auto data2 = mne::executable_dir() / "../resources/data";\n'
            'const auto tool2 = mne::executable_dir() / "mne_anonymize";\n'
        )
        entries, _ = self.fixture.collect()
        self.assertEqual([], vti.check_shared_scratch_files(entries))


class TestNames(ValidatorTestCase):
    def test_project_name_must_match_directory(self) -> None:
        directory = self.fixture.testframes / "test_alpha"
        directory.mkdir()
        (directory / "CMakeLists.txt").write_text(
            LEAF_TEMPLATE.format(name="test_beta", extra=ADD_TEST), encoding="utf-8"
        )
        self.fixture._registered.append("test_alpha")
        entries, _ = self.fixture.collect()
        self.assertIn("TI020", self.codes(vti.check_names(entries)))

    def test_matching_names_pass(self) -> None:
        self.fixture.add_test_dir("test_alpha")
        self.fixture.add_test_dir("test_beta")
        entries, _ = self.fixture.collect()
        self.assertEqual([], vti.check_names(entries))


class TestTimeouts(ValidatorTestCase):
    def _with_timeout(self, seconds: int) -> dict:
        self.fixture.add_test_dir(
            "test_alpha",
            extra=f"{ADD_TEST}\nset_tests_properties(${{PROJECT_NAME}} PROPERTIES TIMEOUT {seconds})",
        )
        entries, _ = self.fixture.collect()
        return entries

    def test_timeout_within_bounds_passes(self) -> None:
        entries = self._with_timeout(600)
        self.assertEqual(600, entries["test_alpha"].timeout)
        self.assertEqual([], vti.check_timeouts(entries, self.policy))

    def test_timeout_below_the_floor_is_an_error(self) -> None:
        self.assertIn("TI040", self.codes(vti.check_timeouts(self._with_timeout(1), self.policy)))

    def test_timeout_above_the_ceiling_is_an_error(self) -> None:
        self.assertIn("TI040", self.codes(vti.check_timeouts(self._with_timeout(99999), self.policy)))


class TestRatchet(ValidatorTestCase):
    def test_exceeding_the_ratchet_is_an_error(self) -> None:
        self.fixture.add_test_dir("test_alpha")
        entries, _ = self.fixture.collect()
        self.policy["ratchet"] = {"max_tests_without_labels": 0, "max_tests_without_timeout": 0, "max_placeholder_assertions": 0}
        findings, actual = vti.check_ratchets(entries, self.policy)
        self.assertEqual({"max_tests_without_labels": 1, "max_tests_without_timeout": 1, "max_placeholder_assertions": 0}, actual)
        self.assertEqual(["TI051", "TI051"], self.codes(findings))

    def test_placeholder_assertions_are_counted(self) -> None:
        # Assertions that cannot fail: QVERIFY(true) and "x || !x"
        self.fixture.add_test_dir("test_alpha", extra="mne_add_test(${PROJECT_NAME} LABELS unit TIMEOUT 60)")
        (self.fixture.testframes / "test_alpha" / "test_alpha.cpp").write_text(
            "QVERIFY(true);\nQVERIFY( true );\nQVERIFY(a.isEmpty() || !a.isEmpty());\nQVERIFY(ok);\nMNE_VERIFY(true);\n",
            encoding="utf-8",
        )
        entries, _ = self.fixture.collect()
        self.policy["ratchet"] = {"max_tests_without_labels": 0, "max_tests_without_timeout": 0, "max_placeholder_assertions": 2}
        findings, actual = vti.check_ratchets(entries, self.policy)
        self.assertEqual(4, actual["max_placeholder_assertions"])
        self.assertEqual(["TI051"], self.codes(findings))

    def test_slack_in_the_ratchet_only_warns(self) -> None:
        self.fixture.add_test_dir("test_alpha")
        entries, _ = self.fixture.collect()
        self.policy["ratchet"] = {"max_tests_without_labels": 5, "max_tests_without_timeout": 5, "max_placeholder_assertions": 0}
        findings, _ = vti.check_ratchets(entries, self.policy)
        self.assertEqual(["TI052", "TI052"], self.codes(findings))
        self.assertTrue(all(f.severity == "warning" for f in findings))


class TestCTestCrossCheck(ValidatorTestCase):
    def test_test_missing_from_ctest_is_an_error(self) -> None:
        self.fixture.add_test_dir("test_alpha")
        entries, _ = self.fixture.collect()
        ctest = self.root / "ctest.json"
        ctest.write_text(json.dumps({"tests": []}), encoding="utf-8")
        self.assertIn("TI081", self.codes(vti.check_ctest_json(entries, ctest)))

    def test_matching_inventories_pass(self) -> None:
        self.fixture.add_test_dir("test_alpha")
        entries, _ = self.fixture.collect()
        ctest = self.root / "ctest.json"
        ctest.write_text(json.dumps({"tests": [{"name": "test_alpha"}]}), encoding="utf-8")
        self.assertEqual([], vti.check_ctest_json(entries, ctest))

    def test_tests_named_after_their_folder_count(self) -> None:
        self.fixture.add_test_dir("test_alpha")
        entries, _ = self.fixture.collect()
        ctest = self.root / "ctest.json"
        ctest.write_text(json.dumps({"tests": [{"name": "test_alpha_one"}, {"name": "test_alpha_two"}]}), encoding="utf-8")
        self.assertEqual([], vti.check_ctest_json(entries, ctest))

    def test_gui_test_needs_a_qt_platform(self) -> None:
        self.fixture.add_test_dir("test_alpha")
        entries, _ = self.fixture.collect()
        ctest = self.root / "ctest.json"

        def gui_test(environment: list[str]) -> dict:
            return {
                "name": "test_alpha",
                "properties": [
                    {"name": "LABELS", "value": ["unit", "gui"]},
                    {"name": "ENVIRONMENT", "value": environment},
                ],
            }

        ctest.write_text(json.dumps({"tests": [gui_test(["DYLD_LIBRARY_PATH=/x"])]}), encoding="utf-8")
        self.assertIn("TI083", self.codes(vti.check_ctest_json(entries, ctest)))
        ctest.write_text(json.dumps({"tests": [gui_test(["QT_QPA_PLATFORM=offscreen"])]}), encoding="utf-8")
        self.assertEqual([], vti.check_ctest_json(entries, ctest))

class TestConditionalRegistration(ValidatorTestCase):
    GUARDED = "\n".join(
        [
            "if(NOT TARGET some_tool)",
            "    message(STATUS \"skipping\")",
            "    return()",
            "endif()",
            "",
            ADD_TEST,
        ]
    )

    def test_add_test_behind_an_early_return_is_reported(self) -> None:
        self.fixture.add_test_dir("test_guarded", extra=self.GUARDED)
        entries, _ = self.fixture.collect()
        self.assertTrue(entries["test_guarded"].guarded_registration)
        findings = vti.check_conditional_registration(entries, self.policy)
        self.assertIn("TI012", self.codes(findings))

    def test_declared_conditional_test_is_accepted(self) -> None:
        self.fixture.add_test_dir("test_guarded", extra=self.GUARDED)
        entries, _ = self.fixture.collect()
        self.policy["conditional"] = {"test_guarded": "Skipped when some_tool is not built."}
        self.assertEqual(vti.check_conditional_registration(entries, self.policy), [])

    def test_declaration_without_a_reason_is_refused(self) -> None:
        self.fixture.add_test_dir("test_guarded", extra=self.GUARDED)
        entries, _ = self.fixture.collect()
        self.policy["conditional"] = {"test_guarded": "   "}
        findings = vti.check_conditional_registration(entries, self.policy)
        self.assertIn("TI012", self.codes(findings))

    def test_unconditional_registration_is_not_reported(self) -> None:
        self.fixture.add_test_dir("test_plain")
        entries, _ = self.fixture.collect()
        self.assertFalse(entries["test_plain"].guarded_registration)
        self.assertEqual(vti.check_conditional_registration(entries, self.policy), [])

    def test_return_after_add_test_is_not_a_guard(self) -> None:
        self.fixture.add_test_dir("test_late_return", extra=ADD_TEST + "\n\nif(APPLE)\n    return()\nendif()")
        entries, _ = self.fixture.collect()
        self.assertFalse(entries["test_late_return"].guarded_registration)
        self.assertEqual(vti.check_conditional_registration(entries, self.policy), [])

    def test_commented_out_return_is_not_a_guard(self) -> None:
        self.fixture.add_test_dir("test_commented", extra="# return()\n" + ADD_TEST)
        entries, _ = self.fixture.collect()
        self.assertFalse(entries["test_commented"].guarded_registration)

    def test_declaration_for_an_unknown_test_is_refused(self) -> None:
        self.fixture.add_test_dir("test_plain")
        entries, _ = self.fixture.collect()
        self.policy["conditional"] = {"test_gone": "stale"}
        findings = vti.check_conditional_registration(entries, self.policy)
        self.assertIn("TI013", self.codes(findings))

    def test_stale_declaration_is_reported_as_a_warning(self) -> None:
        self.fixture.add_test_dir("test_plain")
        entries, _ = self.fixture.collect()
        self.policy["conditional"] = {"test_plain": "no longer guarded"}
        findings = vti.check_conditional_registration(entries, self.policy)
        self.assertEqual(self.codes(findings), ["TI013"])
        self.assertEqual(findings[0].severity, "warning")


# --------------------------------------------------------------------------------------------------------
# The shipped policy must itself be valid
# --------------------------------------------------------------------------------------------------------


class TestShippedPolicy(unittest.TestCase):
    def test_policy_parses_and_declares_the_required_keys(self) -> None:
        policy = json.loads(vti.POLICY_FILE.read_text(encoding="utf-8"))
        self.assertIn("allowed_labels", policy)
        self.assertIn("timeout_seconds", policy)
        self.assertIn("unregistered", policy)
        self.assertIn("max_tests_without_labels", policy["ratchet"])
        self.assertIn("max_tests_without_timeout", policy["ratchet"])
        self.assertIsInstance(policy["quarantine"], list)

    def test_every_unregistered_entry_states_a_reason(self) -> None:
        policy = json.loads(vti.POLICY_FILE.read_text(encoding="utf-8"))
        for name, reason in policy["unregistered"].items():
            self.assertTrue(str(reason).strip(), f"{name} is excused without a reason")

    def test_every_conditional_entry_states_a_reason(self) -> None:
        policy = json.loads(vti.POLICY_FILE.read_text(encoding="utf-8"))
        for name, reason in policy["conditional"].items():
            self.assertTrue(str(reason).strip(), f"{name} is declared conditional without a reason")

    def test_conditional_list_matches_the_real_tree(self) -> None:
        """The declared list is a defect inventory; it must not drift from what is actually guarded."""
        entries, _ = vti.collect_inventory(vti.TESTFRAMES_DIR, vti.ROOT_TEST_CMAKE)
        policy = json.loads(vti.POLICY_FILE.read_text(encoding="utf-8"))
        guarded = {name for name, entry in entries.items() if entry.registered and entry.guarded_registration}
        self.assertEqual(guarded, set(policy["conditional"]))


if __name__ == "__main__":
    unittest.main()
