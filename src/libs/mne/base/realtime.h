//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     realtime.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MNE_NONBLOCKING marks a function that runs on a real-time thread; the effect-analysis policy.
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
 *
 * Effect-analysis policy. The compiler checks every call in an MNE_NONBLOCKING function: the callee must be
 * MNE_NONBLOCKING itself, or inline with a body that is. Eigen is not annotated, and the analysis does not see
 * that the resizing and copying paths of an Eigen assignment are never taken on storage that prepare() sized.
 * Per-block Eigen code is therefore limited to expressions that are allocation-free on preallocated storage:
 * coefficient-wise expressions, assignments into a Block or Map of storage of the right size, lazyProduct(),
 * matrix-vector products with contiguous operands, and matrix-matrix products of tiles small enough that Eigen
 * packs them on the stack (above EIGEN_STACK_ALLOCATION_LIMIT it packs them on the heap); no decomposition, no
 * temporary. Such kernels are kept in functions of their own, defined between MNE_NONBLOCKING_UNCHECKED_BEGIN and
 * MNE_NONBLOCKING_UNCHECKED_END, so the compiler still checks the functions that call them; the kernels themselves
 * are checked at run time by RealtimeSanitizer (-fsanitize=realtime), which reports every allocation, lock and
 * blocking call made on a real-time thread. The same holds for the few other calls the analysis cannot see through (Eigen's FFT on
 * a plan made in prepare(), the wake-up of a waiting reader). Code that is known to allocate per block, in a
 * node whose NodeSpec says allocation_free = false, runs inside a RealtimeExemption.
 *
 * Parallel work. A real-time thread that splits a block across threads runs it with the overload of
 * ThreadPool::parallel_for_partitions() that takes a deadline: it works on its own partitions and on every partition
 * nobody has started, and waits for the rest by spinning with the CPU's pause instruction, never sleeping, yielding
 * or waiting in the kernel. Work still running elsewhere at the deadline makes the block late, which the caller
 * reports (the engine as a deadline incident at the outputs to a person downstream), rather than sleeping. The one
 * system call on the path is waking sleeping workers, an atomic notify that never waits.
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

/**
 * @def MNE_NONBLOCKING_CALLEE
 * MNE_NONBLOCKING for the compiler's analysis, but no real-time entry point for RealtimeSanitizer: it checks the
 * function only when a real-time function calls it. For functions that also run on the control path with work
 * that is not real-time safe there, such as the destructor of an error value that frees its context only for
 * errors the per-block functions never create. @since 3.0.0
 */
#if defined(__has_cpp_attribute)
#if __has_cpp_attribute(clang::nonblocking)
#define MNE_NONBLOCKING_CALLEE [[clang::nonblocking]] __attribute__((no_sanitize("realtime")))
#endif
#endif

#ifndef MNE_NONBLOCKING_CALLEE
#define MNE_NONBLOCKING_CALLEE
#endif

// MNE_REALTIME_SANITIZER is defined when the code is built with RealtimeSanitizer (-fsanitize=realtime)
#if defined(__has_feature)
#if __has_feature(realtime_sanitizer)
#define MNE_REALTIME_SANITIZER
#endif
#endif

#ifdef MNE_REALTIME_SANITIZER
#include <sanitizer/rtsan_interface.h>
#endif

/**
 * @def MNE_NONBLOCKING_UNCHECKED_BEGIN
 * Starts a region of MNE_NONBLOCKING functions whose calls the compiler does not check (-Wfunction-effects);
 * RealtimeSanitizer still checks them at run time. Only for kernels that call Eigen or another library the
 * analysis cannot see through, following the policy above. @since 3.0.0
 *
 * @def MNE_NONBLOCKING_UNCHECKED_END
 * Ends the region MNE_NONBLOCKING_UNCHECKED_BEGIN started. @since 3.0.0
 */
#if defined(__clang__) && defined(__has_warning)
#if __has_warning("-Wfunction-effects")
#define MNE_NONBLOCKING_UNCHECKED_BEGIN _Pragma("clang diagnostic push") _Pragma("clang diagnostic ignored \"-Wfunction-effects\"")
#define MNE_NONBLOCKING_UNCHECKED_END _Pragma("clang diagnostic pop")
#endif
#endif

#ifndef MNE_NONBLOCKING_UNCHECKED_BEGIN
#define MNE_NONBLOCKING_UNCHECKED_BEGIN
#define MNE_NONBLOCKING_UNCHECKED_END
#endif

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Marks code in an MNE_NONBLOCKING function that is known to allocate or block: while it lives,
 * RealtimeSanitizer does not report the calling thread. Only for nodes whose NodeSpec says
 * allocation_free = false (their per-block work still needs a redesign); the calls inside are left out of the
 * compiler's check with MNE_NONBLOCKING_UNCHECKED_BEGIN as well. Without RealtimeSanitizer it does nothing.
 *
 * @brief Scope in which RealtimeSanitizer does not report allocations and blocking calls.
 *
 * @since 3.0.0
 */
class RealtimeExemption
{
public:
    MNE_NONBLOCKING_UNCHECKED_BEGIN
    /** Stops RealtimeSanitizer from reporting the calling thread. */
    RealtimeExemption() noexcept MNE_NONBLOCKING
    {
#ifdef MNE_REALTIME_SANITIZER
        __rtsan_disable();
#endif
    }

    /** Lets RealtimeSanitizer report the calling thread again. */
    ~RealtimeExemption() MNE_NONBLOCKING
    {
#ifdef MNE_REALTIME_SANITIZER
        __rtsan_enable();
#endif
    }
    MNE_NONBLOCKING_UNCHECKED_END

    RealtimeExemption(const RealtimeExemption&) = delete;
    RealtimeExemption& operator=(const RealtimeExemption&) = delete;
    RealtimeExemption(RealtimeExemption&&) = delete;
    RealtimeExemption& operator=(RealtimeExemption&&) = delete;
};

} // namespace mne

#endif // BASE_REALTIME_H
