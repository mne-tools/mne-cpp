---
mode: agent
description: >
  Run a periodic code-quality AND performance optimization pass on the
  mne-cpp codebase. Pick a small, focused batch of items from
  doc/dev-notes/optimization-requirements.md, apply fixes, measure perf
  impact when relevant, verify the build is warning-free, and update the
  Progress Tracker.
---

# Code & Performance Optimization Pass

Use this prompt whenever you want to do a focused, repeatable sweep on
mne-cpp. Each invocation is one independent iteration that should leave the
codebase **measurably better in code quality, runtime performance, or both**.

Idiomatic / beautiful C++ and raw runtime speed are co-equal goals here.
Making a hot loop 20% faster is as valuable as eliminating 50 C-style casts.

> **Important — scope of performance sweeps.** Performance optimization is
> **not limited** to the items currently listed in
> `doc/dev-notes/optimization-requirements.md` § 5. The whole `src/` tree is
> always in scope: any hot path, any algorithm, any allocation pattern, any
> Eigen expression, any I/O loop — in any library, tool, or application — is
> a valid target if profiling proves it matters. The listed items are
> _starting points_, not a closed backlog. Whenever you find a new hotspot,
> fix it **and** add it to § 5 (with measured numbers) so the next pass
> benefits.
>
> Code-quality sweeps may also operate on the full tree, but the listed
> items in §§ 2–4, 6–11 capture the highest-impact known issues; prefer them
> first.

## Source of truth

All work items, priorities, and metrics live in
[`doc/dev-notes/optimization-requirements.md`](../../doc/dev-notes/optimization-requirements.md).

That document tracks:

- Raw pointers / RAII gaps (§ 2)
- C-style patterns: casts, `goto`, `printf`, `NULL`, `#define` constants (§ 3)
- Architecture / design smells (§ 4)
- **Performance hotspots & techniques (§ 5)** — reserve, deep copies, Eigen,
  parallelism (§ 5.7), SIMD/vectorization (§ 5.8), allocations (§ 5.9),
  profiling workflow (§ 5.10), build flags (§ 5.11), regression guards (§ 5.12)
- Eigen adoption & numerical types (§ 6)
- Smart pointer policy (§ 7)
- Thread safety (§ 8)
- Documentation quality (§ 9)
- Test quality & cross-validation gaps (§ 10)
- C++ modernization (§ 11; the code base is on C++23)
- `mne_analyze` plugin feature parity (§ 15)
- Live metrics dashboard (§ 13.6)
- Progress tracker — append every iteration (§ 14)

## Design criteria (they outrank every optimization)

- **Scientific correctness first (D45).** A faster or cleaner result must stay the same result: compare it with
  MNE-Python (values *and* where they land: peak vertex, label, MRI position, coordinate frame) or with a closed form,
  with a stated tolerance. Look at every figure the change affects. MNE-CPP never implements a known MNE-Python bug.
- **Minimal dependencies (D65).** Each dependency is pinned, built from source in the toolchain, confined to one target
  and trimmed to what it uses. No new third-party dependency in an optimization pass. HDF5 is read and written without
  libhdf5 (D66).
- **Qt-free.** Every library except the Qt display backend `mne_viz_qt`, every tool and every example is Qt-free and
  builds with `-DMNE_BUILD_QT=OFF`. The applications run on the shared frame (`src/libs/mne/viz`) with the SDL or the
  Qt backend. Settings are JSON in `user_settings_dir()` (no `QSettings`).
- **Every action is a command.** Applications keep their logic in commands of one registry (schema, description,
  examples, a structured error with a hint), used alike by the user interface, scripts and agents (MCP, D23/D67).
  Long commands run as jobs with progress and cancel; nothing blocks the window.
- **Ratchets never weaken.** Ceilings and floors only move in the good direction: coverage
  (`coverage_policy.json`), access-header cost, header policy, Qt usage, maintainability, dead code, static size,
  clang-tidy baseline, parity matrix, latency budgets (`scripts/quality/*_policy.json`). An optimization that would
  break one is reworked, not the ratchet.
- **Portable C++23.** MSVC, GCC 14 (`-O3`, coverage) and Clang must all build it warning-free:
  - widen narrow unsigned operands before comparing them with unsigned values (MSVC C4018);
  - no shadowing (MSVC C4456–C4458; check changed files with clang `-Wshadow-all`);
  - never two stream or cursor reads in one expression or as arguments of one call (the evaluation order differs);
  - no Eigen `maxCoeff(&row, &col)` / `minCoeff(&…)` on dynamic matrices (GCC 14 at `-O3`; use a loop);
  - bound every allocation sized from a file field (Windows does not overcommit).

## Workflow for one optimization pass

1. **Pick a batch.** Either:
   - Choose one item from `optimization-requirements.md`:
     - The next-highest-impact P0/P1 cluster from the priority matrix (§ 12)
     - One concrete metric from § 13.6 to drive toward 0
     - One performance hotspot from § 5 (parallelism, SIMD, allocations…)
     - One `mne_analyze` task from § 15 (H1–H6, M1–M14, L1–L5)
     - A single non-idiomatic file flagged in §§ 2–4
   - **Or** discover a new target by profiling / scanning the full `src/`
     tree (especially valid for performance work — see scope note above).
     If you find one, fix it _and_ append it to § 5 of the requirements
     doc with measured numbers so the backlog stays current.
   Keep the batch small enough to verify in one full build.

2. **Scan the codebase** to confirm scope and find every occurrence
   (`grep_search` / `semantic_search`). For perf work, also identify the
   representative dataset / benchmark you'll use to measure (§ 5.10).

3. **Measure baseline (perf changes only).** Before touching code:
   - Time the affected path 3× with `std::chrono::steady_clock`, Instruments (macOS), or
     `perf` (Linux). Record min/median/max wall-clock, and peak RSS if
     allocation work.
   - Capture a flamegraph or top-N hot frames if the change targets a hot
     loop. This proves you're optimizing the right place.

4. **Apply fixes** following project conventions:
   - C++23. Qt (the pinned version of `src/3rdparty/external_deps.env`) only in the display backend `mne_viz_qt`;
     every other library, the tools and the examples are Qt-free and build with `-DMNE_BUILD_QT=OFF`
   - Include sections with banners, one access header per library in consumers (examples, tools, applications) and
     the exact class headers inside libraries (`check_headers.py`, see `AGENTS.md`)
   - SPDX header (`SPDX-License-Identifier: BSD-3-Clause`, see `AGENTS.md`) on new
     files; Doxygen on new APIs with `@since`
   - Format changed files with clang-format 21.1.8:
     `python3 scripts/quality/check_format.py --fix`
   - Naming: `MyClass`, `myFunction`, free functions in `snake_case`,
     `m_typeMeaningfulName` (see `contr-style.mdx`)
   - **Zero warnings** — treat every compiler warning as a build break
   - `static_cast`/`reinterpret_cast` over C-style casts
   - `mne::Log` (`Log::info`/`Log::warning`/`Log::critical`, `std::format`
     syntax) over `printf` and `qDebug`/`qInfo`/`qWarning`, which only the
     display libraries use
   - `nullptr` over `NULL`
   - `inline constexpr` over `#define` numeric constants
   - `enum class` over plain `enum`
   - `override` on every overriding virtual
   - `[[nodiscard]]` on pure-query methods
   - Smart pointers (`std::unique_ptr` / `std::shared_ptr`; `QSharedPointer`
     only in Qt code) over raw `new`
   - Prefer Eigen `Map<const ...>` for read-only views

   **Performance-specific moves (§ 5):**
   - `reserve()` before any known-size append loop
   - `.noalias()` on non-aliasing matrix multiplications
   - `mne::ThreadPool` (`<mne/base/thread_pool.h>`: `parallel_for()`,
     `parallel_map()`) for embarrassingly parallel loops
   - Hoist heap allocations out of hot loops; reuse thread-local buffers
   - Eigen array expressions over hand-rolled scalar loops (vectorization)
   - Replace O(n²) scans with KD-tree / hash / Dijkstra where called for
   - `mne::ThreadPool` is sized by `MNE_CPP_THREADS`; check a parallel change with one and with two workers too
   - In the user interface: measure frame times (p99) while scrolling and dragging, and move work off the frame
     into jobs or prefetching
   - `std::move` on rvalue arguments into `make_shared` / `emplace_back`

5. **Build & verify.** Build the affected targets in **Release** (performance work demands optimized builds) with
   `nice -n 15` and `-j3`:
   ```sh
   cmake --build build/developer-dynamic -j3 2>&1 | tail -50
   ```
   The build must end with **0 errors and 0 new warnings**. Run the relevant tests; run
   `python3 scripts/data/link_test_data.py --check` first, since tests that need data skip silently without it. Tests
   use the framework of `src/tests/common/mne_test.h` and `mne_add_test()`; private classes compiled into a test use
   `mne_test_private_sources()` so coverage sees them. Comparisons are exact only for data MNE-CPP did not compute;
   computed values get a stated tolerance. Text fixtures compared byte for byte are `-text` in `.gitattributes`.

6. **Measure delta (perf changes only).** Re-time the same path with the
   same dataset:
   - Require **≥5% wall-clock improvement** (or a justified structural
     reason — e.g. unblocking a future change) before merging.
   - If the change regresses any other benchmark by >10%, revert or rework.
   - Capture before/after numbers verbatim in the commit message.

7. **Update the Progress Tracker** (§ 14): add a dated row listing the files
   touched, metrics moved, and (for perf) the before/after timings.

8. **Commit on `staging`** with a message of the form:

   For code-quality changes:
   ```
   MAINT: <short summary> (optimization iteration N)

   - <bullet per file/group>
   - Metric movement: <before> → <after>
   - Build: 0 warnings
   ```

   For performance changes:
   ```
   ENH: <short summary> (optimization iteration N)

   - <bullet per file/group>
   - Hotspot: <function / loop / file:line>
   - Dataset: <fixture used>
   - Wall-clock: <before> ms → <after> ms (−XX%)
   - Build: 0 warnings
   ```

   Before `git push origin staging`:
   - regenerate what the change makes stale: `doc/build-api-docs.sh --no-site`, `scripts/doxy2mdx/generate_examples.py`
     when examples changed, `scripts/doc/command_reference.py --bin out/Release/bin` when commands changed,
     `scripts/compliance/traceability.py`, and `scripts/quality/generate_quality_report.py` (twice, then `--check`);
   - run the quality gates (`check_format.py`, `check_headers.py`, `check_free_functions.py`,
     `check_backend_structure.py`, `audit_qt_usage.py --ceilings`, `measure_access_headers.py --check`, the
     traceability and parity checks);
   - after pushing, watch CI and fix a failure at once.

## Constraints

- **Never** flag warnings or pre-existing errors as "out of scope" — fix them
  immediately or reduce the batch size until the build is clean.
- **Never** push directly to `main`; staging only.
- **Never** claim a perf improvement without a measured before/after.
- **Don't** mix unrelated refactors into one commit.
- **Don't** sacrifice correctness or readability for marginal speedups.
  Prefer the simplest change that hits the target; document the trade-off if
  forced to write less idiomatic code for a measured win.
- **Don't** introduce new third-party dependencies as part of an optimization
  pass; raise that separately (D65).
- **Never** weaken a ratchet (raise a ceiling, lower a floor, exclude a file) to make a change pass.
- **Never** write into `resources/data` or `~/mne_data`; work on copies.
- **Never** let a test or a benchmark open a browser, a file manager or a system dialog (`MNE_CPP_OPEN_URLS=0`), and
  stop every process it starts.
- **Do** prefix commits with `FIX:`, `ENH:`, `MAINT:`, `DOC:`, `TEST:` or `CI:`, without AI co-author trailers.
- **Do** add a focused unit test when fixing a bug uncovered during cleanup
  (§ 10), and a benchmark in `src/tests/` whenever a hot path is
  optimized (§ 5.12).

## Reference docs

- [`doc/dev-notes/optimization-requirements.md`](../../doc/dev-notes/optimization-requirements.md) — work items, priorities, metrics, perf workflow
- [`doc/dev-notes/gap-analysis.md`](../../doc/dev-notes/gap-analysis.md) — feature gaps vs MNE-Python and MNE-C
- [`doc/dev-notes/v3.0.0-requirements.md`](../../doc/dev-notes/v3.0.0-requirements.md) — current release scope
- [`AGENTS.md`](../../AGENTS.md) and [`contr-style.mdx`](../../doc/website/docs/development/contr-style.mdx) — coding conventions enforced by tooling
- [`.github/prompts/app-audit.prompt.md`](app-audit.prompt.md), [`ux-consistency-audit.prompt.md`](ux-consistency-audit.prompt.md),
  [`agent-mcp-audit.prompt.md`](agent-mcp-audit.prompt.md) — the audits whose findings feed optimization work
- `CHANGELOG.md` — keep release notes synchronized when work is user-visible
