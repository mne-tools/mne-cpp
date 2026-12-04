//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     realtime.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MNE_NONBLOCKING: marks a function that runs on a real-time thread.
 *
 * The real-time standard of MNE-CPP (T14.2) splits a streaming API into prepare(), which allocates and may fail,
 * and a per-block function, which is noexcept, allocates nothing, takes no lock, does not block and returns its
 * errors as values. MNE_NONBLOCKING marks such a per-block function. It expands to [[clang::nonblocking]] where
 * the compiler has it (Clang 20 and later), so Clang's function effect analysis (-Wfunction-effects) rejects
 * allocation, locks and blocking calls in it at compile time, and RealtimeSanitizer checks it at run time; on
 * other compilers it expands to nothing. It goes after noexcept:
 *
 * @code
 * BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING;
 * @endcode
 */

#ifndef BASE_REALTIME_H
#define BASE_REALTIME_H

#if defined(__has_cpp_attribute)
#if __has_cpp_attribute(clang::nonblocking)
#define MNE_NONBLOCKING [[clang::nonblocking]]
#endif
#endif

#ifndef MNE_NONBLOCKING
#define MNE_NONBLOCKING
#endif

#endif // BASE_REALTIME_H
