# Agent Instructions

Guidance for coding agents working in this repository. The coding conventions are documented in
[contr-style.mdx](doc/website/docs/development/contr-style.mdx); the rules below are the ones enforced by tooling.

## Continuing MNE-CPP 3.0

Start with the [30 December migration handoff](doc/dev-notes/v3.0.0-handoff-2026-12-30.md) for setup, scientific oracles and interrupted qualification. The [3.0 requirements and decisions](doc/dev-notes/v3.0.0-requirements.md) remain authoritative. Recheck the current SHA and evidence before claiming a gate has passed.

## Formatting

- C/C++ under `src/` (excluding `src/3rdparty`) is formatted with the repository [.clang-format](.clang-format),
  using the pinned clang-format version (`pip install clang-format==21.1.8`).
- Check or fix changed files before committing:
  ```bash
  python3 scripts/quality/check_format.py          # files changed vs origin/staging
  python3 scripts/quality/check_format.py --fix    # reformat them in place
  ```
- Do not fight the formatter by hand and avoid formatting-only changes to unrelated code.

## Include sections

Includes are grouped under banners in this order; a section without includes has no banner
(checked and fixed by `check_format.py`, see [include_sections.py](scripts/quality/include_sections.py)):

```cpp
//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "own_header.h"
#include <mne/base/other_mne_cpp_header.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================
```

Keep `//====...` separator lines unchanged; do not wrap or shorten them.

## Library boundaries

Prefer an existing library or a subdirectory owned by it. Before adding or removing a library, review the dependency
layers, installed SDK, ABI and build cost with the maintainer. Use native C++23 matrix views and owners, not
consumer adapters. The Eigen bridge is private to math implementation files. Do not include it in other libraries,
tools, examples or tests. Do not expose Eigen in new SDK headers or add transitive dependencies for convenience.

Choose types by what the data means at the call site. Prefer `Matrix` and `Vector` for owned mathematical
objects and `MatrixView` and `VectorView` for borrowed mathematical operands. Prefer `std::span` for borrowed
sequences of samples, indices or buffer elements. `VectorView<T>` is an alias for `std::span<T>`: choose the
spelling that makes the operation clear, without adding wrappers, conversions or unnecessary dependencies.

For offline formulas, prefer readable native expressions such as `y - A * x` and `X * X.T() / (n - 1)` for
centred real samples. Use `.H()` when the transpose must conjugate. Use preallocated kernels in real-time paths.

## Which header to include

- Examples, tools and applications include one access header per library they use (`#include <mne/core/core.h>`),
  not the header of a class (`check_headers.py`, rule `consumer`).
- Library code includes the exact header of each class it uses, never another library's access header.
- Tests include the exact headers of the unit they test.

## File header

For new code created in agent sessions, use only the requesting contributor's own name and email, including in
scripts and build files. Check the Git author identity in the current worktree (`git -c user.useConfigOnly=true var GIT_AUTHOR_IDENT`).
If it is missing or does not belong to the contributor, ask them rather than guessing or copying another author's details.
Keep `MNE-CPP Authors` as the copyright holder, not the author. Preserve existing contributors' credits when editing their work.
In project, application and release histories, credit contributors across generations. A file byline or the latest
rewrite does not establish sole authorship of a product or method. Use the project's credits and the original papers.

New `.h` and `.cpp` files start with the SPDX header:

```cpp
//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) <year> MNE-CPP Authors
 *
 * @file     <filename>
 * @author   <contributor name> <contributor email>
 * @since    <version>
 * @date     <Month Year>
 * @brief    <Short description of the file contents>.
 */
```

Include guards follow `<MODULE>_<FILE>_H`, e.g. `BASE_XML_H`.

## Naming

Classes `MyClass`, member functions `myFunction`, free functions `my_function` (snake case, checked by
`check_free_functions.py`), member variables `m_typeMeaningfulName`. Document new APIs with Doxygen comments
including `@since`.

## Product and engineering priorities

**User experience is the top product priority.** Make MNE-CPP beautiful and a pleasure to use, from the first
website visit to the code people write every day. Treat clarity, visual quality and consistency as part of the work,
not a polish pass before release. Review the actual task from the user's perspective:

- Library: design expressive, idiomatic C++ that researchers familiar with Python, NumPy and MNE-Python can
  read. Start with the call site. Use familiar scientific names, make units and shapes explicit, and let the
  formula stand out without conversion boilerplate.
- CLI: read the command and its output. Make defaults predictable, units explicit and errors actionable.
- Website, docs and examples: follow the links, run the example and check that the result matches what the page promises.
- Applications and figures: inspect the rendered result. Check hierarchy, typography, spacing, accessibility and the path
  through loading, empty states, errors and recovery. Use the same scientific terms across all surfaces.

For engineering trade-offs, use this order:

1. Scientific correctness. Verify values, units, timing and placement independently.
2. Runtime performance. Measure representative workloads, including allocations and latency on real-time paths.
3. Compile time. Keep public headers small and benchmark changes without trading away numerical accuracy or runtime speed.

## Scientific correctness

Scientific correctness is a non-negotiable requirement, above features, schedules and every other gate: a change
is not done until its results are verified, and a correctness defect preempts other work. Passing builds and tests are
not enough (decision D45 in [v3.0.0-requirements.md](doc/dev-notes/v3.0.0-requirements.md)):

- Compare results with MNE-Python where it has a counterpart, including where they land (peak vertex, label, MRI
  position), not only matrices; elsewhere use a closed form.
- Look at every figure you produce and check it against the expected anatomy (auditory responses on the superior
  temporal gyrus, visual responses on the calcarine cortex, sensors over the helmet region of the scalp).
- Treat warnings about placement as errors: sources off the mesh, empty clusters, missing or mismatched coordinate
  transforms.
- Keep vertex indices, source indices and cluster or label ids apart, and know the coordinate frame (device, head,
  MRI) of every position you combine.

## Test data

Tests that need data skip without a word when `resources/data/mne-cpp-test-data` is empty. Run
`python3 scripts/data/link_test_data.py --check` before trusting a test run. A link to a local clone made by
`link_test_data.py` is marked skip-worktree; without that mark `git reset --hard`, `git checkout -- .` and
`git stash` replace the link with an empty directory.

## Commits

Prefix commit messages and PR titles with `FIX:`, `ENH:`, `MAINT:`, `DOC:`, `TEST:` or `CI:`.
Use the same contributor's own Git identity for agent-session commits. Never append co-author trailers.
