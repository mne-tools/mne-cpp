//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mutex_lock_counter.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Counts every pthread_mutex_lock of the process, for proving that parallel loops take no lock.
 *
 * Loaded at launch with the test, this library replaces pthread_mutex_lock for every image of the process: on
 * macOS through dyld's interposing section, on Linux by defining the symbol ahead of libc in the global lookup
 * order. std::mutex, std::condition_variable and the standard library's own locks all end up there.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <dlfcn.h>
#include <pthread.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <cstdint>

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{
std::atomic<std::uint64_t> g_locks{0};
} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

/** @return The number of pthread_mutex_lock calls in the process since it started. */
extern "C" __attribute__((visibility("default"))) std::uint64_t mutex_lock_count()
{
    return g_locks.load(std::memory_order_relaxed);
}

#if defined(__APPLE__)

extern "C" int counting_mutex_lock(pthread_mutex_t* mutex)
{
    g_locks.fetch_add(1, std::memory_order_relaxed);
    return pthread_mutex_lock(mutex);
}

// dyld calls the replacement wherever an image of the process calls the original
__attribute__((used)) static const struct
{
    const void* replacement;
    const void* replacee;
} g_interpose __attribute__((section("__DATA,__interpose"))) = {reinterpret_cast<const void*>(&counting_mutex_lock),
                                                                reinterpret_cast<const void*>(&pthread_mutex_lock)};

#else

extern "C" __attribute__((visibility("default"))) int pthread_mutex_lock(pthread_mutex_t* mutex)
{
    using Lock = int (*)(pthread_mutex_t*);
    // A plain atomic, not a function-local static: its guard could itself lock a mutex
    static std::atomic<Lock> next{nullptr};
    Lock lock = next.load(std::memory_order_acquire);
    if (lock == nullptr) {
        lock = reinterpret_cast<Lock>(dlsym(RTLD_NEXT, "pthread_mutex_lock"));
        next.store(lock, std::memory_order_release);
    }
    g_locks.fetch_add(1, std::memory_order_relaxed);
    return lock(mutex);
}

#endif
