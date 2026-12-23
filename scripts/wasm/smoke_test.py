#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Load the pages of the browser builds in headless Chromium and check that each draws its first frame.
"""Smoke test of the browser builds (D51).

Serves a folder of pages (``out/wasm/bin`` or ``out/wasm/examples``) with the COOP/COEP headers that isolate them,
opens each page in headless Chromium (Playwright), waits until the program has drawn its first frame into the canvas
(the page sets ``window.mneFirstFrame``), takes a screenshot and fails on any console error, uncaught exception or
abort. ``--open <file>`` also opens a file through the program's file picker in every page given a command with
``--command <page>=<command>`` (run from the command palette, Ctrl+K) and takes a second screenshot after
``--settle`` seconds. For ``inspect.library.open`` pass a small BIDS folder with a recording and a power line
frequency sidecar; the test also waits for metadata and a preview in the page's cache.

Usage
-----
    python3 scripts/wasm/smoke_test.py out/wasm/bin --screenshots out/wasm/screenshots
    python3 scripts/wasm/smoke_test.py out/wasm/bin --page mne_browse --command mne_browse=browse.open \
        --open resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif

Needs ``pip install playwright`` and ``playwright install chromium`` (or ``--channel chrome`` for an installed
Chrome).

Exit codes
----------
    0   every page drew its first frame without an error
    1   a page failed (each failure is listed)
    2   no page found
"""

from __future__ import annotations

import argparse
import functools
import http.server
import sys
import threading
import time
from pathlib import Path


class IsolatingHandler(http.server.SimpleHTTPRequestHandler):
    """Serves files with the headers of a cross-origin isolated page (SharedArrayBuffer for the threads)."""

    extensions_map = {**http.server.SimpleHTTPRequestHandler.extensions_map, ".wasm": "application/wasm",
                      ".js": "text/javascript", ".webmanifest": "application/manifest+json"}

    def end_headers(self) -> None:
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        self.send_header("Cache-Control", "no-store")
        super().end_headers()

    def log_message(self, format: str, *args) -> None:  # noqa: A002 - the signature of the base class
        pass


def serve(folder: Path) -> tuple[http.server.ThreadingHTTPServer, int]:
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(IsolatingHandler, directory=str(folder)))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server, server.server_address[1]


def check_page(browser, url: str, name: str, screenshots: Path, timeout: float, open_file: Path | None, command: str | None, settle: float,
               scale: float) -> list[str]:
    """Loads one page; returns its failures."""
    failures: list[str] = []
    page = browser.new_page(viewport={"width": 1600, "height": 1000}, device_scale_factor=scale)
    errors: list[str] = []
    page.on("console", lambda message: errors.append(f"console {message.type}: {message.text}") if message.type == "error" else None)
    page.on("pageerror", lambda error: errors.append(f"uncaught: {error}"))
    if name == "mne_inspect":
        page.on("download", lambda download: errors.append(f"unexpected download: {download.suggested_filename}"))
    started = time.monotonic()
    page.goto(url)
    try:
        page.wait_for_function("window.mneFirstFrame === true", timeout=timeout * 1000)
    except Exception:  # noqa: BLE001 - Playwright's timeout
        status = page.evaluate("document.getElementById('mne-status') ? document.getElementById('mne-status').textContent : ''")
        failures.append(f"{name}: no first frame within {timeout:.0f} s ({status.strip()})")
    first_frame = time.monotonic() - started
    page.wait_for_timeout(1000)
    shot = screenshots / f"{name}.png"
    page.screenshot(path=str(shot))
    print(f"{name}: first frame after {first_frame:.1f} s, {shot}")
    if open_file is not None and command and not failures:
        try:
            with page.expect_file_chooser(timeout=15000) as chooser:
                page.keyboard.press("Control+K")
                page.wait_for_timeout(500)
                page.keyboard.type(command)
                page.wait_for_timeout(500)
                page.keyboard.press("Enter")
            chooser.value.set_files(str(open_file))
            if command == "inspect.library.open":
                # The picker must preserve the folder tree. A flat file list cannot supply the BIDS sidecar.
                page.wait_for_function("""() => {
                    const fs = Module.FS;
                    const root = '/home/web_user/.cache/mne-cpp/mne_inspect';
                    const entries = path => {
                        try { return fs.readdir(path).filter(name => !name.startsWith('.')); }
                        catch { return []; } // The scan and preview workers create these folders asynchronously.
                    };
                    return entries(root + '/headers').some(file => {
                        if (!file.endsWith('.json')) return false;
                        const data = JSON.parse(fs.readFile(root + '/headers/' + file, {encoding: 'utf8'}));
                        return Object.values(data.items).some(item => !item.error && item.info.channels > 0 &&
                            item.info.source.line_freq === 'sidecar');
                    }) && entries(root + '/previews').some(dir =>
                        entries(root + '/previews/' + dir).some(file => file.endsWith('.png')));
                }""", timeout=timeout * 1000)
            page.wait_for_timeout(settle * 1000)
            shot = screenshots / f"{name}-opened.png"
            page.screenshot(path=str(shot))
            print(f"{name}: opened {open_file.name}, {shot}")
        except Exception as error:  # noqa: BLE001 - Playwright's timeout
            failures.append(f"{name}: {command} failed for {open_file.name} ({error})")
    failures += [f"{name}: {error}" for error in errors]
    page.close()
    return failures


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("folder", type=Path, help="folder of the pages, e.g. out/wasm/bin")
    parser.add_argument("--page", action="append", default=[], help="only this page (without .html); repeatable")
    parser.add_argument("--query", default="", help="the query of every page's address, e.g. arg=--browser")
    parser.add_argument("--screenshots", type=Path, default=None, help="folder of the screenshots (default: <folder>/screenshots)")
    parser.add_argument("--timeout", type=float, default=120.0, help="seconds until the first frame")
    parser.add_argument("--open", type=Path, default=None, help="a file or BIDS folder to open through the page's picker")
    parser.add_argument("--command", action="append", default=[], help="<page>=<command> that opens the file picker of a page")
    parser.add_argument("--settle", type=float, default=10.0, help="seconds to wait after opening the file")
    parser.add_argument("--scale", type=float, default=1.0, help="the devicePixelRatio of the pages, e.g. 2 for HiDPI")
    parser.add_argument("--channel", default=None, help="a Playwright browser channel, e.g. chrome")
    parser.add_argument("--executable", default=None, help="the Chromium to run instead of Playwright's")
    args = parser.parse_args()

    from playwright.sync_api import sync_playwright

    folder = args.folder.resolve()
    # The pages of programs; index.html and other pages without a program of their own are not tested
    pages = sorted(path.stem for path in folder.glob("*.html") if path.with_suffix(".wasm").exists())
    if args.page:
        pages = [page for page in pages if page in args.page]
    if not pages:
        print(f"no pages in {folder}", file=sys.stderr)
        return 2
    screenshots = (args.screenshots or folder / "screenshots").resolve()
    screenshots.mkdir(parents=True, exist_ok=True)
    server, port = serve(folder)
    failures: list[str] = []
    try:
        with sync_playwright() as playwright:
            browser = playwright.chromium.launch(channel=args.channel, executable_path=args.executable, args=["--enable-unsafe-swiftshader"])
            commands = dict(entry.split("=", 1) for entry in args.command)
            for name in pages:
                query = f"?{args.query}" if args.query else ""
                failures += check_page(browser, f"http://127.0.0.1:{port}/{name}.html{query}", name, screenshots, args.timeout,
                                       args.open.resolve() if args.open else None, commands.get(name), args.settle, args.scale)
            browser.close()
    finally:
        server.shutdown()
    for failure in failures:
        print(f"FAILED {failure}", file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
