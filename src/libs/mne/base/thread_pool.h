//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     thread_pool.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Persistent worker pool with futures and real-time capable parallel loops, in standard C++.
 */

#ifndef BASE_THREAD_POOL_H
#define BASE_THREAD_POOL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "base_global.h"
#include "realtime.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstddef>
#include <functional>
#include <future>
#include <memory>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Runs tasks and parallel loops on a fixed set of persistent worker threads.
 *
 * The workers are started once, in the constructor. A parallel loop (parallel_for(), parallel_for_partitions(),
 * parallel_map()) blocks until done, and the calling thread works through the range too, so loops may be nested or
 * called from a task of the same pool without deadlocking.
 *
 * <b>Real time.</b> After the first loop, parallel_for() and parallel_for_partitions() allocate no memory and take
 * no lock: the loop is described in one of a fixed number of pre-allocated slots and distributed through atomics.
 * Idle workers spin for spin_duration() and then sleep on an atomic wait (a futex on Linux, a ulock on macOS,
 * WaitOnAddress on Windows); waking them costs one system call only if a worker sleeps. Workers can be pinned to
 * cores (pin_worker(), pin_workers()). submit() and parallel_map() allocate, so they are for offline work.
 *
 * <b>The real-time caller.</b> A thread that waits for the end of a loop with parallel_for() spins, yields its
 * core and finally sleeps, which suits offline callers but not a real-time thread. A real-time thread runs its loops
 * with the overload of parallel_for_partitions() that takes a deadline: the caller works through its own partitions
 * and takes over every partition no other thread has started, then waits for those still running elsewhere by
 * spinning on an atomic with the CPU's pause instruction (pause on x86, isb on AArch64). It never sleeps, yields or
 * waits in the kernel, whatever the load; a loop not finished by the deadline is reported to the caller, which
 * reports the missed deadline as an incident. Waking sleeping workers is the one system call on its path: an atomic
 * notify (a futex wake on Linux, __ulock_wake on macOS, WakeByAddressAll on Windows) that takes no lock, never
 * waits and is made only while a worker sleeps. Workers sleep between loops, off the real-time path.
 *
 * <b>Scheduling.</b> Schedule::Guided hands out shrinking chunks, so uneven work and cores of unequal speed finish
 * together; it suits offline analysis. Schedule::Fixed and parallel_for_partitions() split the range into
 * contiguous partitions whose bounds depend only on the range and the number of partitions; with a fixed number
 * of partitions and partial results combined in partition order, a reduction is bit-identical for every number
 * of threads.
 *
 * <b>Errors.</b> The pool uses no exceptions and builds with -fno-exceptions. A loop body must not throw: like the
 * function of a std::thread, a body that throws calls std::terminate. A task given to submit() may throw when
 * exceptions are enabled; the future rethrows it.
 *
 * @snippet ex_base/main.cpp thread_pool_usage
 */
class BASESHARED_EXPORT ThreadPool
{
public:
    /** How parallel_for() splits its range. */
    enum class Schedule
    {
        Guided, /**< Shrinking chunks taken on demand; balances uneven work. */
        Fixed   /**< One contiguous partition per participating thread, bounds independent of timing. */
    };

    //=========================================================================================================
    /**
     * Starts the workers.
     *
     * @param[in] threads   Number of workers; 0 for one per hardware thread.
     */
    explicit ThreadPool(std::size_t threads = 0);

    /** Runs the tasks still queued, then joins the workers. */
    ~ThreadPool();

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    //=========================================================================================================
    /**
     * The pool shared by the libraries, made at the first call: one worker per hardware thread, or as many workers as
     * the environment variable MNE_CPP_THREADS names when it holds a whole number from 1 to 1024. The variable lets a
     * test run on as few threads as a small machine has (ctest's ENVIRONMENT, e.g. MNE_CPP_THREADS=1), and a machine
     * shared with other work leave cores to it.
     *
     * @return The shared pool.
     */
    static ThreadPool& global();

    /** @return The number of workers. */
    std::size_t thread_count() const;

    /** @return The number of submitted tasks that are queued or running; 0 once the pool is idle. */
    std::size_t active_count() const;

    //=========================================================================================================
    /**
     * Pins a worker to a core. Best effort: on Linux the worker runs only on @p core (pthread_setaffinity_np), on
     * Windows likewise (SetThreadAffinityMask, cores below 64). macOS has no core affinity; the worker gets an
     * affinity tag (a hint to share caches with workers of the same tag) where the kernel supports it, which Apple
     * silicon does not. Other platforms do nothing.
     *
     * @param[in] worker   Index of the worker, below thread_count().
     * @param[in] core     Index of the logical core.
     *
     * @return Whether the operating system accepted the request.
     *
     * @since 3.0.0
     */
    bool pin_worker(std::size_t worker, std::size_t core);

    //=========================================================================================================
    /**
     * Pins worker i to core @p first_core + i, see pin_worker().
     *
     * @param[in] first_core   Core of the first worker.
     *
     * @return The number of workers pinned.
     *
     * @since 3.0.0
     */
    std::size_t pin_workers(std::size_t first_core = 0);

    //=========================================================================================================
    /**
     * Sets how long an idle worker, and a caller waiting for the end of a loop, spin before they sleep. Longer
     * spinning wakes faster for loops in quick succession (a real-time block every few milliseconds) at the cost of
     * busy cores; 0 sleeps at once. A caller of the overload of parallel_for_partitions() with a deadline never
     * sleeps.
     *
     * @param[in] spin   The spin duration; 50 microseconds by default.
     *
     * @since 3.0.0
     */
    void set_spin_duration(std::chrono::microseconds spin);

    /**
     * @return How long idle threads spin before they sleep.
     *
     * @since 3.0.0
     */
    std::chrono::microseconds spin_duration() const;

    //=========================================================================================================
    /**
     * Queues @p task. Allocates and locks; for offline work.
     *
     * @param[in] task   Callable without arguments.
     *
     * @return Its result, or the exception it threw.
     */
    template<typename F>
    std::future<std::invoke_result_t<F>> submit(F task)
    {
        using R = std::invoke_result_t<F>;
        auto packaged = std::make_shared<std::packaged_task<R()>>(std::move(task));
        std::future<R> result = packaged->get_future();
        enqueue([packaged] { (*packaged)(); });
        return result;
    }

    //=========================================================================================================
    /**
     * Calls @p body(i) for every i in [@p begin, @p end) and returns when all calls have finished. Allocates
     * nothing and takes no lock.
     *
     * @param[in] begin      First index.
     * @param[in] end        One past the last index; an empty range does nothing.
     * @param[in] body       Called once per index, from any thread; must not throw.
     * @param[in] schedule   How the range is split.
     */
    template<typename F>
    void parallel_for(std::size_t begin, std::size_t end, F&& body, Schedule schedule = Schedule::Guided)
    {
        using Body = std::remove_reference_t<F>;
        if constexpr (std::is_function_v<Body>) {
            Body* function = body;
            parallel_for(begin, end, function, schedule);
        } else {
            run(begin, end, schedule == Schedule::Fixed ? 0 : kGuided, &call_indices<Body>, erase(body));
        }
    }

    //=========================================================================================================
    /**
     * Splits [@p begin, @p end) into @p partitions contiguous ranges and calls @p body(partition, first, last) once
     * for each non-empty range. The bounds depend only on the range and @p partitions, never on the number of
     * threads or their timing; partition p starts at begin + p * (count / partitions) + min(p, count % partitions).
     * Each participating thread first works through its own consecutive block of partitions, then helps with the
     * others. Allocates nothing and takes no lock.
     *
     * For a reduction that is bit-identical for every number of threads, keep @p partitions fixed, store the
     * partial result of each partition by its index, and combine the partial results in partition order.
     *
     * @param[in] begin        First index.
     * @param[in] end          One past the last index; an empty range does nothing.
     * @param[in] partitions   Number of partitions; 0 for one per participating thread (thread_count() + 1).
     * @param[in] body         Called as body(partition, first, last) with first < last, from any thread; must not
     *                         throw.
     *
     * @since 3.0.0
     */
    template<typename F>
    void parallel_for_partitions(std::size_t begin, std::size_t end, std::size_t partitions, F&& body)
    {
        using Body = std::remove_reference_t<F>;
        if constexpr (std::is_function_v<Body>) {
            Body* function = body;
            parallel_for_partitions(begin, end, partitions, function);
        } else {
            run(begin, end, partitions == 0 ? thread_count() + 1 : partitions, &call_ranges<Body>, erase(body));
        }
    }

    //=========================================================================================================
    /**
     * parallel_for_partitions() for a real-time thread, with the same partitions and the same order of work. The
     * calling thread works through its own block of partitions and takes over every partition that no other thread
     * has started; then it waits for the partitions still running on other threads by spinning on an atomic with the
     * CPU's pause instruction. It never sleeps, yields its core or waits in the kernel, so the wait makes no
     * blocking system call however loaded the machine is. A partition still running at @p deadline (a worker
     * descheduled by the operating system, or a body that takes too long) makes the loop late: the caller goes on
     * spinning until it returns, since it runs @p body, which the caller owns, and reports the lateness in its
     * return value, so the caller can report the missed deadline. Allocates nothing and takes no lock; waking
     * sleeping workers is an atomic notify, a system call that never waits, made only while a worker sleeps.
     *
     * @param[in] begin        First index.
     * @param[in] end          One past the last index; an empty range does nothing.
     * @param[in] partitions   Number of partitions; 0 for one per participating thread (thread_count() + 1).
     * @param[in] body         Called as body(partition, first, last) with first < last, from any thread; must not
     *                         throw, and must be real-time safe itself.
     * @param[in] deadline     When every partition should have returned; std::chrono::steady_clock::time_point::max()
     *                         for none, which spares the reading of the clock.
     *
     * @return Whether every partition had returned by @p deadline.
     *
     * @since 3.0.0
     */
    template<typename F>
    bool parallel_for_partitions(std::size_t begin, std::size_t end, std::size_t partitions, F&& body, std::chrono::steady_clock::time_point deadline) noexcept
        MNE_NONBLOCKING
    {
        using Body = std::remove_reference_t<F>;
        if constexpr (std::is_function_v<Body>) {
            Body* function = body;
            return parallel_for_partitions(begin, end, partitions, function, deadline);
        } else {
            return run_by(begin, end, partitions, &call_ranges<Body>, erase(body), deadline);
        }
    }

    //=========================================================================================================
    /**
     * @param[in] input   The values.
     * @param[in] f       Called once per value, from any thread; must not throw.
     *
     * @return f applied to every value of @p input, in the order of @p input.
     */
    template<typename T, typename F>
    auto parallel_map(const std::vector<T>& input, F f) -> std::vector<std::invoke_result_t<F, const T&>>
    {
        std::vector<std::invoke_result_t<F, const T&>> output(input.size());
        parallel_for(0, input.size(), [&](std::size_t i) { output[i] = f(input[i]); });
        return output;
    }

private:
    /** Runs a loop body over [first, last); partition is the index of the range (0 for guided chunks). */
    using RangeFunction = void (*)(void* body, std::size_t partition, std::size_t first, std::size_t last) noexcept;

    /** The partition count that selects guided scheduling. */
    static constexpr std::size_t kGuided = static_cast<std::size_t>(-1);

    template<typename Body>
    static void call_indices(void* body, std::size_t /*partition*/, std::size_t first, std::size_t last) noexcept
    {
        Body& f = *static_cast<Body*>(body);
        for (std::size_t i = first; i < last; ++i) {
            f(i);
        }
    }

    template<typename Body>
    static void call_ranges(void* body, std::size_t partition, std::size_t first, std::size_t last) noexcept
    {
        (*static_cast<Body*>(body))(partition, first, last);
    }

    template<typename Body>
    static void* erase(Body& body) noexcept MNE_NONBLOCKING
    {
        return const_cast<void*>(static_cast<const void*>(std::addressof(body)));
    }

    /** Runs a loop; partitions is kGuided for guided scheduling, 0 for one partition per participating thread. */
    void run(std::size_t begin, std::size_t end, std::size_t partitions, RangeFunction function, void* body);

    /** Runs a loop of fixed partitions (0: one per participating thread) for a real-time caller, see the overload of
     * parallel_for_partitions() with a deadline; returns whether it finished by @p deadline. */
    bool run_by(std::size_t begin, std::size_t end, std::size_t partitions, RangeFunction function, void* body,
                std::chrono::steady_clock::time_point deadline) noexcept MNE_NONBLOCKING;
    void enqueue(std::function<void()> task);

    struct State;
    std::unique_ptr<State> m_state;
};

//=============================================================================================================
/**
 * Pins the calling thread to a core, with the same platform rules as ThreadPool::pin_worker(). A real-time thread
 * that runs parallel loops takes part in them, so it is pinned like the workers.
 *
 * @param[in] core   Index of the logical core.
 *
 * @return Whether the operating system accepted the request.
 *
 * @since 3.0.0
 */
BASESHARED_EXPORT bool pin_current_thread(std::size_t core);

} // namespace mne

#endif // BASE_THREAD_POOL_H
