#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    2.4.0
# @date     October, 2026
#
#
# @brief    Run the built examples and collect their figures and console output for the website.
"""Run the built examples and collect their figures and console output for the website.

Every example runs with its default options, ``MNE_CPP_FIGURE_DIR`` pointing at
a scratch directory and ``QT_QPA_PLATFORM=offscreen``. The PNGs it writes
through ``mne::viz::FigureWriter`` (or, in an example on the standard library
only, its own ``PNGFigureWriter``) and its
console output (``output.txt``, with the repository path made relative) replace
the previous results in ``<out>/<name>/`` (default
``doc/website/static/img/examples``, which is not committed: the gallery is
generated on the fly, G11). ``generate_examples.py`` then lists them on the
example's page.

An example that fails, or needs data that is not installed, keeps its previous
results and is reported. The examples need the MNE sample dataset in
``resources/data/MNE-sample-data`` and ``resources/data/mne-cpp-test-data``.

``--check`` applies the rules of G11 to every example that ran: it exits 0, and
each figure decodes, is at least 400 x 300 pixels, is not of one colour and has
a caption; an example that is not listed in
``scripts/quality/example_figures_policy.json`` (the examples without a figure
yet) writes at least one figure, and a skipped example has to be listed. It
also checks where the figures place their data (T19.4) and the placement
warnings of the run (T19.6) with ``placement.py``: the placement records an
example writes next to its figures (``NN_<name>.placement.json``) must meet the
expectations of ``src/examples/<name>/expected_anatomy.json``, every figure of
an example that places data in space is listed there, and a warning tagged
``[placement/<code>]`` fails the run unless the example lists its code with a
reason.

Usage
-----
    python3 scripts/doxy2mdx/run_examples.py                       # every example
    python3 scripts/doxy2mdx/run_examples.py ex_averaging ex_tf_plot
    python3 scripts/doxy2mdx/run_examples.py --bin out/Release/examples --out /tmp/figures --check
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import generate_examples as gen  # noqa: E402
import placement  # noqa: E402

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "quality"))

import audit_example_figures  # noqa: E402
import validate_screenshots  # noqa: E402

TIMEOUT = 600
MIN_WIDTH, MIN_HEIGHT = 400, 300
# Messages of the offscreen platform plugin, not of the example.
QT_NOISE = re.compile(r"Populating font family aliases|does not support propagateSizeHints")
# Examples that need a network or end in an interactive 3D view that does not close on its own.
SKIP = {"ex_viz_sdl": "needs SDL3 (BUILD_VIZ_SDL), an interactive window"}


def executable(bin_dir: Path, name: str) -> Path | None:
    """The example binary."""
    for candidate in (bin_dir / name, bin_dir / f"{name}.exe"):
        if candidate.is_file():
            return candidate
    return None


def capture(command: list[str], cwd: str, env: dict[str, str]) -> tuple[int, str]:
    """Run *command* and return its exit code and console output, stdout and stderr in the order written.

    On POSIX both streams share a pseudo-terminal, so the program line-buffers stdout as in a terminal.
    """
    if os.name == "nt":
        done = subprocess.run(command, cwd=cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                              errors="replace", timeout=TIMEOUT)
        return done.returncode, done.stdout
    import pty
    import select
    master, slave = pty.openpty()
    chunks = []
    try:
        with subprocess.Popen(command, cwd=cwd, env=env, stdin=subprocess.DEVNULL, stdout=slave, stderr=slave) as process:
            os.close(slave)
            deadline = time.monotonic() + TIMEOUT
            while True:
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    process.kill()
                    raise subprocess.TimeoutExpired(command, TIMEOUT)
                if not select.select([master], [], [], remaining)[0]:
                    continue
                try:
                    data = os.read(master, 65536)
                except OSError:  # EIO once the program has closed the terminal
                    break
                if not data:
                    break
                chunks.append(data)
            returncode = process.wait()
    finally:
        os.close(master)
    return returncode, b"".join(chunks).decode("utf-8", "replace").replace("\r\n", "\n")


def figure_problems(png: Path) -> list[str]:
    """Violations of the G11 figure rules: decodes, at least 400 x 300 pixels, not of one colour, captioned."""
    try:
        image = validate_screenshots.decode_png(png.read_bytes())
    except validate_screenshots.PngError as error:
        return [f"{png.name}: {error}"]
    problems = [f"{png.name}: {p}" for p in validate_screenshots.image_problems(image, None) if p.startswith("blank")]
    if image.width < MIN_WIDTH or image.height < MIN_HEIGHT:
        problems.append(f"{png.name}: {image.width} x {image.height} pixels, smaller than {MIN_WIDTH} x {MIN_HEIGHT}")
    if not gen.png_caption(png).strip():
        problems.append(f"{png.name}: no caption (Description text chunk)")
    return problems


def run(name: str, binary: Path, root: Path, out: Path | None = None) -> tuple[bool, str]:
    """Run one example into a scratch directory; on success move its results into <out>/<name>."""
    with tempfile.TemporaryDirectory() as tmp:
        figures = Path(tmp) / "figures"
        figures.mkdir()
        env = dict(os.environ, MNE_CPP_FIGURE_DIR=str(figures), QT_QPA_PLATFORM="offscreen")
        try:
            returncode, output = capture([str(binary)], tmp, env)
        except subprocess.TimeoutExpired:
            return False, f"timed out after {TIMEOUT} s"
        output = output.replace(f"{binary.parent}/../", "").replace(f"{root}/", "")
        output = "\n".join(line for line in output.splitlines() if not QT_NOISE.search(line))
        if returncode != 0:
            tail = "\n    ".join(output.strip().splitlines()[-5:])
            return False, f"exit code {returncode}\n    {tail}"
        target = (out if out is not None else root / gen.GALLERY) / name
        shutil.rmtree(target, ignore_errors=True)
        target.mkdir(parents=True)
        for result in sorted([*figures.glob("*.png"), *figures.glob(f"*{placement.RECORD_SUFFIX}")]):
            shutil.move(result, target / result.name)
        (target / "output.txt").write_text(output.strip() + "\n", encoding="utf-8")
        return True, f"{len(list(target.glob('*.png')))} figure(s), {len(output.splitlines())} output line(s)"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("names", nargs="*", help="examples to run (default: all)")
    parser.add_argument("--bin", type=Path, default=gen.REPO_ROOT / "out/Release/examples",
                        help="directory of the built examples")
    parser.add_argument("--out", type=Path, default=gen.REPO_ROOT / gen.GALLERY,
                        help="directory the results go to, one subdirectory per example")
    parser.add_argument("--check", action="store_true", help="fail on examples that break the G11 rules")
    args = parser.parse_args(argv)
    root = gen.REPO_ROOT
    out = args.out.resolve()
    names = args.names or audit_example_figures.examples(root)
    without = set(audit_example_figures.load_policy().get("without_figure", []))
    failed = []
    skipped = 0
    for name in names:
        if name in SKIP:
            print(f"skip {name}: {SKIP[name]}")
            skipped += 1
            if args.check and name not in without:
                failed.append(name)
                print(f"FAIL {name}: skipped, but not listed as an example without a figure")
            continue
        binary = executable(args.bin.resolve(), name)
        if binary is None:
            failed.append(name)
            print(f"FAIL {name}: not built in {args.bin}")
            continue
        ok, message = run(name, binary, root, out)
        if ok and args.check:
            pngs = sorted((out / name).glob("*.png"))
            problems = [p for png in pngs for p in figure_problems(png)]
            if not pngs and name not in without:
                problems.append("wrote no figure")
            output = (out / name / "output.txt").read_text(encoding="utf-8")
            problems += placement.check_example(name, out / name, output, root)
            if problems:
                ok, message = False, "\n    ".join([message, *problems])
        print(f"{'ok  ' if ok else 'FAIL'} {name}: {message}", flush=True)
        if not ok:
            failed.append(name)
    print(f"\n{len(names) - len(failed) - skipped} of {len(names)} examples ran, {skipped} skipped; regenerate the pages with "
          "python3 scripts/doxy2mdx/generate_examples.py")
    return 1 if failed else 0

if __name__ == "__main__":
    sys.exit(main())
