# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Tests for scripts/generate_contributors.py."""

import importlib.util
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
_spec = importlib.util.spec_from_file_location("generate_contributors", REPO_ROOT / "scripts" / "generate_contributors.py")
generate = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(generate)


class ContributorsTest(unittest.TestCase):
    def test_identities_are_merged_ranked_and_bots_dropped(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp)

            def commit(name: str, email: str) -> None:
                subprocess.run(["git", "-c", f"user.name={name}", "-c", f"user.email={email}", "commit", "-q",
                                "--allow-empty", "-m", "x"], cwd=repo, check=True)

            subprocess.run(["git", "init", "-q"], cwd=repo, check=True)
            (repo / ".mailmap").write_text("Lorenz Esch <lorenzesch@hotmail.com> <lorenz.esch@tu-ilmenau.de>\n"
                                           "Lorenz Esch <lorenzesch@hotmail.com>\n")
            for _ in range(2):
                commit("Christoph Dinh", "christoph.dinh@mne-cpp.org")
            commit("LorenzE", "lorenzesch@hotmail.com")
            commit("lorenz_e", "lorenz.esch@tu-ilmenau.de")
            commit("Lorenz Esch", "lorenz.esch@tu-ilmenau.de")
            commit("dependabot[bot]", "bot@users.noreply.github.com")
            commit("Someone New", "new@example.org")
            # A merge counts, as on GitHub's contributor graph
            base = subprocess.run(["git", "rev-parse", "HEAD"], cwd=repo, capture_output=True, text=True,
                                  check=True).stdout.strip()
            subprocess.run(["git", "checkout", "-q", "-b", "side"], cwd=repo, check=True)
            commit("Someone New", "new@example.org")
            subprocess.run(["git", "checkout", "-q", base], cwd=repo, check=True)
            subprocess.run(["git", "-c", "user.name=Christoph Dinh", "-c", "user.email=christoph.dinh@mne-cpp.org",
                            "merge", "-q", "--no-ff", "-m", "merge", "side"], cwd=repo, check=True)
            self.assertEqual(generate.contributors(repo), [
                {"name": "Christoph Dinh", "login": "chdinh", "contributions": 3},
                {"name": "Lorenz Esch", "login": "LorenzE", "contributions": 3},
                {"name": "Someone New", "login": None, "contributions": 2},
            ])

    def test_scan_credits_count_its_paths_and_keep_the_splash_names(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp)
            subprocess.run(["git", "init", "-q"], cwd=repo, check=True)

            def commit(name: str, path: str) -> None:
                (repo / path).parent.mkdir(parents=True, exist_ok=True)
                with (repo / path).open("a") as f:
                    f.write("x")
                subprocess.run(["git", "add", path], cwd=repo, check=True)
                subprocess.run(["git", "-c", f"user.name={name}", "-c", "user.email=a@b.org", "commit", "-q",
                                "-m", "x"], cwd=repo, check=True)

            commit("Lorenz Esch", "applications/mne_x/main.cpp")
            commit("Lorenz Esch", "src/applications/mne_scan/main.cpp")
            commit("Christoph Dinh", "src/apps/mne_scan/main.cpp")
            commit("Someone Else", "src/libs/other.cpp")
            # The tests of the 2.x libraries count too, after they were removed
            commit("Test Author", "src/tests/test_scmeas_measurements/test_scmeas_measurements.cpp")
            subprocess.run(["git", "rm", "-q", "-r", "src/tests"], cwd=repo, check=True)
            subprocess.run(["git", "-c", "user.name=Lorenz Esch", "-c", "user.email=a@b.org", "commit", "-q",
                            "-m", "x"], cwd=repo, check=True)
            credits = generate.scan_credits(repo)
            names = [p["name"] for p in credits["contributors"]]
            self.assertEqual(names[:2], ["Lorenz Esch", "Christoph Dinh"])
            self.assertNotIn("Someone Else", names)
            self.assertIn("Test Author", names)
            self.assertIn("Daniel Baumgarten", names)
            self.assertEqual(len(names), len(set(names)))
            self.assertIn({"name": "Matti S. Hämäläinen"}, credits["scientific"])

    def test_every_github_login_belongs_to_a_mailmap_name(self) -> None:
        mailmap = (REPO_ROOT / ".mailmap").read_text(encoding="utf-8")
        canonical = {line.split(" <", 1)[0] for line in mailmap.splitlines() if line and not line.startswith("#")}
        # Names that need no .mailmap entry because they never committed under another identity
        single_identity = {"Jana Kiesel", "Andrey Parfenov", "Tim Kunze", "Johannes Behrens",
                           "Blerta Hamzallari", "Eric Larson", "Benjamin Kay", "Mainak Jas", "Martin Luessi"}
        self.assertEqual(set(generate.GITHUB_LOGINS) - canonical - single_identity, set())


if __name__ == "__main__":
    unittest.main()
