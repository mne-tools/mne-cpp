//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     allocation_counter.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Counts the heap allocations of one thread, for tests of the real-time standard (T14.2, T14.5).
 *
 * Include it in exactly one translation unit of a test: it replaces the global operator new and delete. Every
 * platform counts operator new; macOS (malloc_logger) and glibc (wrapped malloc, calloc, realloc) also count
 * malloc, which is what Eigen and C libraries allocate with. Sanitizers bring their own allocator, so under them
 * only operator new is counted (mne_test::kMallocCounted is false).
 */

#ifndef MNE_TESTS_COMMON_ALLOCATION_COUNTER_H
#define MNE_TESTS_COMMON_ALLOCATION_COUNTER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#if defined(__APPLE__)
#include <malloc/malloc.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <thread>

#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer) || __has_feature(realtime_sanitizer)
#define MNE_TEST_SANITIZED 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define MNE_TEST_SANITIZED 1
#endif

namespace mne_test
{

inline std::atomic<bool> g_counting{false};
inline std::atomic<std::thread::id> g_countedThread{};
inline std::atomic<std::uint64_t> g_allocations{0};

inline void note_allocation() noexcept
{
    if (g_counting.load(std::memory_order_relaxed) && g_countedThread.load(std::memory_order_relaxed) == std::this_thread::get_id()) {
        g_allocations.fetch_add(1, std::memory_order_relaxed);
    }
}

/** Counts the allocations of the calling thread from construction to stop(). */
class AllocationScope
{
public:
    AllocationScope()
    {
        g_countedThread.store(std::this_thread::get_id());
        g_allocations.store(0);
        g_counting.store(true);
    }
    ~AllocationScope()
    {
        stop();
    }
    AllocationScope(const AllocationScope&) = delete;
    AllocationScope& operator=(const AllocationScope&) = delete;

    /** @return The allocations counted so far; counting stops. */
    std::uint64_t stop()
    {
        g_counting.store(false);
        return g_allocations.load();
    }
};

} // namespace mne_test

#if defined(__APPLE__) && !defined(MNE_TEST_SANITIZED)
extern "C" {
typedef void(malloc_logger_t)(std::uint32_t type, std::uintptr_t arg1, std::uintptr_t arg2, std::uintptr_t arg3, std::uintptr_t result,
                              std::uint32_t num_hot_frames_to_skip);
extern malloc_logger_t* malloc_logger;
}
namespace mne_test
{
inline void count_malloc(std::uint32_t type, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uint32_t)
{
    constexpr std::uint32_t kAllocate = 2; // MALLOC_LOG_TYPE_ALLOCATE
    if ((type & kAllocate) != 0) {
        note_allocation();
    }
}
/** Installs the malloc hook; call once before counting. */
inline void install_malloc_hook()
{
    malloc_logger = &count_malloc;
}
inline constexpr bool kMallocCounted = true;
} // namespace mne_test
#elif defined(__GLIBC__) && !defined(MNE_TEST_SANITIZED)
extern "C" {
void* __libc_malloc(std::size_t size);
void* __libc_calloc(std::size_t count, std::size_t size);
void* __libc_realloc(void* pointer, std::size_t size);
void __libc_free(void* pointer);

void* malloc(std::size_t size)
{
    mne_test::note_allocation();
    return __libc_malloc(size);
}
void* calloc(std::size_t count, std::size_t size)
{
    mne_test::note_allocation();
    return __libc_calloc(count, size);
}
void* realloc(void* pointer, std::size_t size)
{
    mne_test::note_allocation();
    return __libc_realloc(pointer, size);
}
void free(void* pointer)
{
    __libc_free(pointer);
}
}
namespace mne_test
{
/** Installs the malloc hook; call once before counting. */
inline void install_malloc_hook()
{
}
inline constexpr bool kMallocCounted = true;
} // namespace mne_test
#else
namespace mne_test
{
/** Installs the malloc hook; call once before counting. */
inline void install_malloc_hook()
{
}
inline constexpr bool kMallocCounted = false;
} // namespace mne_test
#endif

// Default-aligned blocks come from malloc, so a library that frees them with free() stays correct; where malloc is
// counted, the block is counted there, once
void* operator new(std::size_t size)
{
    if constexpr (!mne_test::kMallocCounted) {
        mne_test::note_allocation();
    }
    if (void* p = std::malloc(size == 0 ? 1 : size)) {
        return p;
    }
    throw std::bad_alloc();
}

void* operator new[](std::size_t size)
{
    return ::operator new(size);
}

// The replaced operator new takes its blocks from malloc, so free() is the matching release; GCC cannot see the
// replacement and reports free() on a new-expression's pointer as mismatched
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif

void operator delete(void* pointer) noexcept
{
    std::free(pointer);
}

void operator delete[](void* pointer) noexcept
{
    std::free(pointer);
}

void operator delete(void* pointer, std::size_t) noexcept
{
    std::free(pointer);
}

void operator delete[](void* pointer, std::size_t) noexcept
{
    std::free(pointer);
}

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

#endif // MNE_TESTS_COMMON_ALLOCATION_COUNTER_H
