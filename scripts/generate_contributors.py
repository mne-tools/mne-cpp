#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write doc/website/src/data/contributors.json from the git history.

Commits, merges included as on GitHub's contributor graph, are counted over the
whole history of the checked-out branch, with every author's identities merged
by ``.mailmap``, so the website ranks people by their actual commits rather
than by the GitHub accounts that happen to be linked to their e-mail addresses.
Needs a full clone (``fetch-depth: 0``)::

    python3 scripts/generate_contributors.py [--out FILE]

With ``--scan`` it writes the credits of MNE Scan instead
(resources/mne_scan/contributors.json, shown in the About panel of the MNE Scan
window): everyone who committed to MNE Scan in any of its eras (MNE-X, the 2.x
application and the 3.0 service and window), the developers named on the 2.x
splash screen, and the scientific direction::

    python3 scripts/generate_contributors.py --scan [--out FILE]
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
OUT_FILE = REPO_ROOT / "doc" / "website" / "src" / "data" / "contributors.json"

# Canonical .mailmap name -> GitHub login (for the avatar and profile link)
GITHUB_LOGINS = {
    "Christoph Dinh": "chdinh",
    "Lorenz Esch": "LorenzE",
    "Gabriel Motta": "gabrielbmotta",
    "Juan Garcia-Prieto": "juangpc",
    "Ruben Dörfel": "RDoerfel",
    "Lars Debor": "1DIce",
    "Viktor Klüber": "ViktorKL",
    "Ricky Tjen": "rickytjen",
    "Jana Kiesel": "JanaKiesel",
    "Martin Henfling": "LostSign",
    "Simon Heinke": "sheinke",
    "Limin Sun": "limin-sun",
    "Florian Schlembach": "floschl",
    "Daniel Knobl": "GBeret",
    "Daniel Strohmeier": "joewalter",
    "Andrey Parfenov": "Andrey1994",
    "Christof Pieloth": "cpieloth",
    "Tim Kunze": "TiKunze",
    "Wayne Mead": "imsorryk",
    "Felix Arndt": "farndt",
    "Louis Eichhorst": "louiseichhorst",
    "Johannes Vorwerk": "johaenns",
    "Johannes Behrens": "jobehrens",
    "Chiran Doshi": "cdoshi",
    "Felix Griesau": "femigr",
    "Andreas Griesshammer": "ag-fieldline",
    "Robert Dicamillo": "buildqa",
    "Alex Rockhill": "alexrockhill",
    "Erik Hornberger": "er06645810",
    "Sugandha Sachdeva": "SachdevaS",
    "Faris Yahya": "mfarisyahya",
    "Blerta Hamzallari": "betaha",
    "Eric Larson": "larsoner",
    "Julius Lerm": "Julius-L",
    "Marco Klamke": "MKlamke",
    "Petros Simidyan": "PetrosSimidyan",
    "Benjamin Kay": "benkay86",
    "Franco Polo": "fjpolo",
    "Mainak Jas": "jasmainak",
    "Martin Luessi": "mluessi",
}
# The paths of MNE Scan in all its eras: MNE-X, the 2.x application with its plugins, libraries and tests (removed
# in 3.0, their history stays), and 3.0
SCAN_PATHS = ("mne_x", "mne_x_libs", "applications/mne_x", "applications/mne_x_libs", "applications/mne_scan",
              "src/applications/mne_scan", "src/apps/mne_scan", "resources/mne_scan",
              "unit_tests/mne_x_plugin_com", "testframes/mne_x_plugin_com", "testframes/deprecated_tests/mne_x_plugin_com",
              "tools/code_snippets/xDisp",
              *(f"src/{root}/{test}" for root in ("testframes", "tests")
                for test in ("test_mne_scan_plugins", "test_scdisp_widgets", "test_scmeas_measurements",
                             "test_scshared_management", "test_writetofile_status", "test_scan2x_capture")))
SCAN_OUT_FILE = REPO_ROOT / "resources" / "mne_scan" / "contributors.json"
# The developers credited on the splash screen of MNE Scan 2.x, some of whom never committed under their name
SCAN_SPLASH = ("Lorenz Esch", "Limin Sun", "Viktor Klüber", "Seok Lew", "Gabriel Motta", "Ruben Dörfel",
               "Daniel Baumgarten", "Christoph Dinh")
SCAN_SCIENTIFIC = ("P. Ellen Grant", "Yoshio Okada", "Jens Haueisen", "Matti S. Hämäläinen")
# Bots and machine accounts are not people
EXCLUDED = re.compile(r"\[bot\]|^MNE CPP$|^GitHub$|^web-flow$")


def contributors(repo: Path, rev: str = "HEAD", paths: tuple[str, ...] = ()) -> list[dict]:
    command = ["git", "shortlog", "-sn", rev]
    if paths:
        command += ["--", *paths]
    log = subprocess.run(command, cwd=repo, capture_output=True, text=True, check=True).stdout
    people = []
    for line in log.splitlines():
        count, name = line.strip().split("\t", 1)
        if EXCLUDED.search(name):
            continue
        people.append({"name": name, "login": GITHUB_LOGINS.get(name), "contributions": int(count)})
    return sorted(people, key=lambda p: (-p["contributions"], p["name"]))


def scan_credits(repo: Path, rev: str = "HEAD") -> dict:
    """The credits of MNE Scan: committers to its paths ranked by commits, then the splash names without commits."""
    people = [p for p in contributors(repo, rev, SCAN_PATHS) if p["name"] not in SCAN_SCIENTIFIC]
    known = {p["name"] for p in people}
    people += [{"name": name, "login": GITHUB_LOGINS.get(name), "contributions": 0}
               for name in SCAN_SPLASH if name not in known]
    return {"contributors": people, "scientific": [{"name": name} for name in SCAN_SCIENTIFIC]}


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--out", type=Path, default=None)
    parser.add_argument("--scan", action="store_true", help="write the credits of MNE Scan")
    args = parser.parse_args(argv)
    out = args.out or (SCAN_OUT_FILE if args.scan else OUT_FILE)
    if subprocess.run(["git", "rev-parse", "--is-shallow-repository"], cwd=REPO_ROOT, capture_output=True,
                      text=True, check=True).stdout.strip() == "true":
        print("error: shallow clone; fetch the full history (fetch-depth: 0)", file=sys.stderr)
        return 1
    data = scan_credits(REPO_ROOT) if args.scan else contributors(REPO_ROOT)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    count = len(data["contributors"]) if args.scan else len(data)
    print(f"wrote {count} contributors to {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
