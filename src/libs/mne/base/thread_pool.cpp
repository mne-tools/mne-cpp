//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     thread_pool.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Definition of @ref mne::ThreadPool.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "thread_pool.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#elif defined(__linux__) && !defined(__ANDROID__)
#include <pthread.h>
#include <sched.h>
#endif

#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
#include <immintrin.h>
#elif defined(_M_ARM64)
#include <intrin.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <system_error>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

// A frame of its own keeps a function's name on the stack the RealtimeSanitizer suppressions match: not inlined,
// and with no tail call, which would replace the frame by the system call it ends in
#if defined(__clang__)
#define MNE_THREAD_POOL_NOINLINE __attribute__((noinline, disable_tail_calls))
#elif defined(__GNUC__)
#define MNE_THREAD_POOL_NOINLINE __attribute__((noinline))
#else
#define MNE_THREAD_POOL_NOINLINE
#endif

namespace
{

constexpr std::size_t kCacheLine = 64;

/** The partition count that selects guided scheduling, as in ThreadPool::kGuided. */
constexpr std::size_t kGuided = static_cast<std::size_t>(-1);

/** The loop body behind a type-erased call, as in ThreadPool::RangeFunction. */
using RangeFunction = void (*)(void* body, std::size_t partition, std::size_t first, std::size_t last) noexcept;

/**
 * Tells the core that the thread spins: pause on x86 hands the pipeline to a sibling hyper-thread and slows the loop
 * down, isb on AArch64 does the same where yield is a no-op (Apple silicon). Neither enters the kernel.
 */
inline void cpu_relax() noexcept MNE_NONBLOCKING_CALLEE
{
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
    _mm_pause();
#elif defined(_M_ARM64)
    __isb(_ARM64_BARRIER_SY);
#elif defined(__aarch64__)
    asm volatile("isb" ::: "memory");
#elif defined(__arm__)
    asm volatile("yield");
#endif
}

/** Spins until @p ready returns true or @p spin has passed; returns whether it became ready. */
template<typename Ready>
bool spin_until(Ready ready, std::chrono::microseconds spin)
{
    if (spin.count() <= 0) {
        return ready();
    }
    const auto deadline = std::chrono::steady_clock::now() + spin;
    for (unsigned k = 1;; ++k) {
        if (ready()) {
            return true;
        }
        cpu_relax();
        // Every 64 rounds: read the clock, which costs more than a pause, and give the core to a thread that waits
        // for one, which may be the one this thread waits for when there are more threads than cores
        if ((k & 63U) == 0) {
            if (std::chrono::steady_clock::now() >= deadline) {
                return ready();
            }
            std::this_thread::yield();
        }
    }
}

bool pin_thread(std::thread::native_handle_type handle, std::size_t core)
{
#if defined(_WIN32) && defined(_MSC_VER)
    if (core >= 64) {
        return false;
    }
    return SetThreadAffinityMask(static_cast<HANDLE>(handle), DWORD_PTR{1} << core) != 0;
#elif defined(__APPLE__)
    // Affinity tags group threads that should share a cache; tag 0 means none, so core c gets tag c + 1
    thread_affinity_policy_data_t policy{static_cast<integer_t>(core + 1)};
    return thread_policy_set(pthread_mach_thread_np(handle), THREAD_AFFINITY_POLICY, reinterpret_cast<thread_policy_t>(&policy),
                             THREAD_AFFINITY_POLICY_COUNT) == KERN_SUCCESS;
#elif defined(__linux__) && !defined(__ANDROID__)
    if (core >= CPU_SETSIZE) {
        return false;
    }
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(core, &set);
    return pthread_setaffinity_np(handle, sizeof(set), &set) == 0;
#else
    static_cast<void>(handle);
    static_cast<void>(core);
    return false;
#endif
}

/** The workers of the global pool: MNE_CPP_THREADS when it holds a whole number from 1 to 1024, else 0 (one per
 * hardware thread). */
std::size_t global_thread_count()
{
    const char* value = std::getenv("MNE_CPP_THREADS"); // NOLINT(concurrency-mt-unsafe): read-only
    if (value == nullptr || *value == '\0') {
        return 0;
    }
    std::size_t threads = 0;
    const char* end = value + std::strlen(value);
    const auto [stop, error] = std::from_chars(value, end, threads);
    return error == std::errc() && stop == end && threads >= 1 && threads <= 1024 ? threads : 0;
}

/** The next partition of one participant's block, on a cache line of its own. */
struct alignas(kCacheLine) PartitionCounter
{
    std::atomic<std::size_t> value{0};
};

/**
 * A parallel loop lives in a slot that the pool allocates once. The caller claims a free slot, describes the loop
 * in it and publishes it by making its sequence number odd; workers join by counting themselves as users and
 * checking that the sequence number has not changed. The caller closes the loop by making the number even again
 * and frees the slot at once; a later caller takes the slot only once the users of the old loop have left.
 */
struct alignas(kCacheLine) LoopSlot
{
    std::atomic<std::uint32_t> owner{0};
    std::atomic<std::uint64_t> sequence{0};
    std::atomic<std::uint32_t> users{0};

    // Written by the caller before publishing, read by the users after joining
    RangeFunction function = nullptr;
    void* body = nullptr;
    std::size_t begin = 0;
    std::size_t count = 0;
    std::size_t partitions = 0; // kGuided for guided scheduling
    std::size_t participants = 1;

    alignas(kCacheLine) std::atomic<std::size_t> next{0};      // guided: offset from begin of the next index
    alignas(kCacheLine) std::atomic<std::size_t> completed{0}; // indices whose calls have returned
    std::atomic<std::uint32_t> finished{0};                    // 1 once completed == count
    std::atomic<std::uint32_t> callerSleeps{0};                // 1 once the caller may sleep on finished
    std::unique_ptr<PartitionCounter[]> nextPartition;         // fixed: next partition of each participant's block
};

// The calls the effect analysis cannot see through; RealtimeSanitizer checks them at run time
MNE_NONBLOCKING_UNCHECKED_BEGIN

/** Calls the loop body of @p slot through its type-erased function. */
inline void call_body(const LoopSlot& slot, std::size_t partition, std::size_t first, std::size_t last) noexcept MNE_NONBLOCKING_CALLEE
{
    slot.function(slot.body, partition, first, last);
}

/** The steady clock; a read costs tens of nanoseconds (vDSO, commpage), no system call. */
std::chrono::steady_clock::time_point steady_now() noexcept MNE_NONBLOCKING_CALLEE
{
    return std::chrono::steady_clock::now();
}

/** Wakes a caller of parallel_for() that sleeps until its loop is finished. */
void wake_caller(LoopSlot& slot) noexcept MNE_NONBLOCKING_CALLEE
{
    slot.finished.notify_one();
}

MNE_NONBLOCKING_UNCHECKED_END

} // namespace

//=============================================================================================================
// DEFINE STATE
//=============================================================================================================

struct ThreadPool::State
{
    static_assert(ThreadPool::kGuided == ::kGuided);
    static_assert(std::is_same_v<ThreadPool::RangeFunction, ::RangeFunction>);

    explicit State(std::size_t threads)
    : slotCount(std::max<std::size_t>(16, 2 * (threads + 1)))
    , slots(std::make_unique<LoopSlot[]>(slotCount))
    {
        for (std::size_t s = 0; s < slotCount; ++s) {
            slots[s].nextPartition = std::make_unique<PartitionCounter[]>(threads + 1);
        }
    }

    std::vector<std::thread> workers;
    const std::size_t slotCount;
    std::unique_ptr<LoopSlot[]> slots;

    alignas(kCacheLine) std::atomic<std::uint32_t> signal{0}; // changes whenever there is new work
    std::atomic<std::uint32_t> sleepers{0};
    std::atomic<bool> stopping{false};
    std::atomic<std::int64_t> spinMicroseconds{50};

    alignas(kCacheLine) std::mutex queueMutex; // only for submitted tasks, never in a parallel loop
    std::deque<std::function<void()>> queue;
    std::atomic<std::size_t> queued{0};
    std::atomic<std::size_t> active{0};

    std::chrono::microseconds spin() const
    {
        return std::chrono::microseconds(spinMicroseconds.load(std::memory_order_relaxed));
    }

    /** Wakes the workers after new work was made visible; a system call only while a worker sleeps. */
    void announce() noexcept MNE_NONBLOCKING_CALLEE
    {
        signal.fetch_add(1, std::memory_order_seq_cst);
        if (sleepers.load(std::memory_order_seq_cst) != 0) {
            wake_sleeping_workers();
        }
    }

    MNE_NONBLOCKING_UNCHECKED_BEGIN
    /**
     * Wakes the sleeping workers: one atomic notify, a futex wake on Linux (through syscall(), which
     * RealtimeSanitizer reports, so the Realtime CI job suppresses it by this name), __ulock_wake on macOS and
     * WakeByAddressAll on Windows. It takes no lock, never waits and allocates nothing.
     */
    MNE_THREAD_POOL_NOINLINE void wake_sleeping_workers() noexcept MNE_NONBLOCKING_CALLEE
    {
        signal.notify_all();
    }
    MNE_NONBLOCKING_UNCHECKED_END

    /**
     * Claims a free slot and publishes a loop in it; null if every slot is busy. A slot whose previous loop still
     * has a user (a descheduled worker) is skipped rather than waited for.
     */
    LoopSlot* open_loop(std::size_t begin, std::size_t count, std::size_t partitions, std::size_t participants, RangeFunction function,
                        void* body) noexcept MNE_NONBLOCKING_CALLEE;

    /** Ends the loop of @p slot once it is finished and frees the slot. */
    static void close_loop(LoopSlot& slot) noexcept MNE_NONBLOCKING_CALLEE
    {
        slot.sequence.store(slot.sequence.load(std::memory_order_relaxed) + 1, std::memory_order_seq_cst);
        slot.owner.store(0, std::memory_order_release);
    }

    /** Spins, then sleeps, until the signal differs from @p seen. */
    void await_signal(std::uint32_t seen)
    {
        if (spin_until([&] { return signal.load(std::memory_order_acquire) != seen; }, spin())) {
            return;
        }
        sleepers.fetch_add(1, std::memory_order_seq_cst);
        if (signal.load(std::memory_order_seq_cst) == seen) {
            signal.wait(seen, std::memory_order_acquire);
        }
        sleepers.fetch_sub(1, std::memory_order_relaxed);
    }

    bool run_queued_task()
    {
        std::function<void()> task;
        {
            std::lock_guard<std::mutex> lock(queueMutex);
            if (queue.empty()) {
                return false;
            }
            task = std::move(queue.front());
            queue.pop_front();
            queued.fetch_sub(1, std::memory_order_relaxed);
        }
        task();
        active.fetch_sub(1, std::memory_order_acq_rel);
        return true;
    }
};

namespace
{

std::size_t partition_first(std::size_t begin, std::size_t count, std::size_t partitions, std::size_t partition) noexcept MNE_NONBLOCKING_CALLEE
{
    return begin + partition * (count / partitions) + std::min(partition, count % partitions);
}

std::size_t partition_first(const LoopSlot& slot, std::size_t partition) noexcept MNE_NONBLOCKING_CALLEE
{
    return partition_first(slot.begin, slot.count, slot.partitions, partition);
}

/** The first partition of a participant's block; block p is [p * Q / P, (p + 1) * Q / P). */
std::size_t block_first(const LoopSlot& slot, std::size_t participant) noexcept MNE_NONBLOCKING_CALLEE
{
    return participant * slot.partitions / slot.participants;
}

// Guided scheduling: each grab takes a share of what is left, so cores of unequal speed finish together
std::size_t run_guided(LoopSlot& slot) noexcept MNE_NONBLOCKING_CALLEE
{
    std::size_t done = 0;
    for (;;) {
        // The share is sized from a possibly stale offset; fetch_add never retries, and a grab past the end is cut.
        // Each participant overshoots at most once, so offsets from begin cannot wrap around.
        const std::size_t seen = slot.next.load(std::memory_order_relaxed);
        if (seen >= slot.count) {
            return done;
        }
        const std::size_t share = std::max<std::size_t>(1, (slot.count - seen) / (2 * slot.participants));
        const std::size_t first = slot.next.fetch_add(share, std::memory_order_relaxed);
        if (first >= slot.count) {
            return done;
        }
        const std::size_t last = std::min(first + share, slot.count);
        call_body(slot, 0, slot.begin + first, slot.begin + last);
        done += last - first;
    }
}

std::size_t run_block(LoopSlot& slot, std::size_t owner) noexcept MNE_NONBLOCKING_CALLEE
{
    std::size_t done = 0;
    const std::size_t last = block_first(slot, owner + 1);
    for (;;) {
        const std::size_t partition = slot.nextPartition[owner].value.fetch_add(1, std::memory_order_relaxed);
        if (partition >= last) {
            return done;
        }
        const std::size_t first = partition_first(slot, partition);
        const std::size_t stop = partition_first(slot, partition + 1);
        if (first < stop) {
            call_body(slot, partition, first, stop);
            done += stop - first;
        }
    }
}

// Fixed partitions: a participant works through its own block, then helps with the blocks of the others, so a
// loop finishes even if a worker is busy elsewhere
std::size_t run_fixed(LoopSlot& slot, std::size_t participant) noexcept MNE_NONBLOCKING_CALLEE
{
    std::size_t done = 0;
    const std::size_t participants = slot.participants;
    const std::size_t own = participant % participants;
    std::size_t k = 0;
    if (participant < participants) {
        done = run_block(slot, own);
        k = 1;
    }
    for (; k < participants; ++k) {
        done += run_block(slot, (own + k) % participants);
    }
    return done;
}

/** Works on the loop of @p slot until nothing is left to take; returns whether any index was done here. */
bool take_part(LoopSlot& slot, std::size_t participant) noexcept MNE_NONBLOCKING_CALLEE
{
    const std::size_t done = slot.partitions == kGuided ? run_guided(slot) : run_fixed(slot, participant);
    if (done == 0) {
        return false;
    }
    // One count per participant and loop, not per chunk, keeps the shared counter off the hot path. Only a caller
    // that announced its sleep is woken (both sides sequentially consistent: it sees finished, or it is seen), so a
    // real-time caller, which spins, never makes the one that finishes the loop issue a system call.
    if (slot.completed.fetch_add(done, std::memory_order_acq_rel) + done == slot.count) {
        slot.finished.store(1, std::memory_order_seq_cst);
        if (slot.callerSleeps.load(std::memory_order_seq_cst) != 0) {
            wake_caller(slot);
        }
    }
    return true;
}

/** Joins the loop of @p slot if one runs there; returns whether any of its work was done here. */
bool join(LoopSlot& slot, std::size_t participant)
{
    const std::uint64_t sequence = slot.sequence.load(std::memory_order_acquire);
    if ((sequence & 1U) == 0) {
        return false;
    }
    slot.users.fetch_add(1, std::memory_order_seq_cst);
    bool ran = false;
    if (slot.sequence.load(std::memory_order_seq_cst) == sequence) {
        ran = take_part(slot, participant);
    }
    slot.users.fetch_sub(1, std::memory_order_release);
    return ran;
}

// Calls the loop body through its type-erased function, which the effect analysis cannot see through
MNE_NONBLOCKING_UNCHECKED_BEGIN

/** Runs a loop on the calling thread alone, in partition order. */
void run_alone(std::size_t begin, std::size_t end, std::size_t partitions, RangeFunction function, void* body) noexcept MNE_NONBLOCKING_CALLEE
{
    if (partitions == kGuided) {
        function(body, 0, begin, end);
        return;
    }
    for (std::size_t p = 0; p < partitions; ++p) {
        const std::size_t first = partition_first(begin, end - begin, partitions, p);
        const std::size_t stop = partition_first(begin, end - begin, partitions, p + 1);
        if (first < stop) {
            function(body, p, first, stop);
        }
    }
}

MNE_NONBLOCKING_UNCHECKED_END

/** The participants of a loop and its partitions (kGuided, or resolved from 0); 1 participant runs it alone. */
struct LoopShape
{
    std::size_t partitions = 0;
    std::size_t participants = 1;
};

LoopShape loop_shape(std::size_t count, std::size_t partitions, std::size_t threads) noexcept MNE_NONBLOCKING_CALLEE
{
    LoopShape shape;
    if (partitions == kGuided) {
        shape.partitions = kGuided;
        shape.participants = std::min(threads, count);
    } else {
        shape.partitions = partitions == 0 ? std::min(threads, count) : partitions;
        shape.participants = std::min(threads, shape.partitions);
    }
    return shape;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS STATE
//=============================================================================================================

LoopSlot* ThreadPool::State::open_loop(std::size_t begin, std::size_t count, std::size_t partitions, std::size_t participants, RangeFunction function,
                                       void* body) noexcept MNE_NONBLOCKING_CALLEE
{
    LoopSlot* slot = nullptr;
    for (std::size_t s = 0; s < slotCount && slot == nullptr; ++s) {
        LoopSlot& candidate = slots[s];
        std::uint32_t free = 0;
        if (candidate.owner.load(std::memory_order_relaxed) == 0 && candidate.owner.compare_exchange_strong(free, 1, std::memory_order_acquire, std::memory_order_relaxed)) {
            if (candidate.users.load(std::memory_order_seq_cst) == 0) {
                slot = &candidate;
            } else {
                candidate.owner.store(0, std::memory_order_release);
            }
        }
    }
    if (slot == nullptr) {
        return nullptr;
    }
    slot->function = function;
    slot->body = body;
    slot->begin = begin;
    slot->count = count;
    slot->partitions = partitions;
    slot->participants = participants;
    slot->next.store(0, std::memory_order_relaxed);
    slot->completed.store(0, std::memory_order_relaxed);
    slot->finished.store(0, std::memory_order_relaxed);
    slot->callerSleeps.store(0, std::memory_order_relaxed);
    if (partitions != kGuided) {
        for (std::size_t p = 0; p < participants; ++p) {
            slot->nextPartition[p].value.store(block_first(*slot, p), std::memory_order_relaxed);
        }
    }
    slot->sequence.store(slot->sequence.load(std::memory_order_relaxed) + 1, std::memory_order_release);
    announce();
    return slot;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ThreadPool::ThreadPool(std::size_t threads)
{
    if (threads == 0) {
        threads = std::max(1u, std::thread::hardware_concurrency());
    }
    m_state = std::make_unique<State>(threads);
    State& state = *m_state;
    state.workers.reserve(threads);
    for (std::size_t w = 0; w < threads; ++w) {
        // Worker w is participant w + 1 of every loop; the caller is participant 0
        state.workers.emplace_back([&state, participant = w + 1]() noexcept {
            for (;;) {
                const std::uint32_t seen = state.signal.load(std::memory_order_seq_cst);
                bool worked = false;
                for (std::size_t s = 0; s < state.slotCount; ++s) {
                    worked = join(state.slots[s], participant) || worked;
                }
                // A submitted task between two rounds of loops, so a steady stream of loops cannot starve it
                if (state.queued.load(std::memory_order_acquire) != 0) {
                    worked = state.run_queued_task() || worked;
                }
                if (worked) {
                    continue;
                }
                if (state.stopping.load(std::memory_order_acquire)) {
                    if (state.queued.load(std::memory_order_acquire) == 0) {
                        return;
                    }
                    continue;
                }
                state.await_signal(seen);
            }
        });
    }
}

//=============================================================================================================

ThreadPool::~ThreadPool()
{
    m_state->stopping.store(true, std::memory_order_release);
    m_state->signal.fetch_add(1, std::memory_order_seq_cst);
    m_state->signal.notify_all();
    for (std::thread& worker : m_state->workers) {
        worker.join();
    }
}

//=============================================================================================================

ThreadPool& ThreadPool::global()
{
    static ThreadPool pool(global_thread_count());
    return pool;
}

//=============================================================================================================

std::size_t ThreadPool::thread_count() const
{
    return m_state->workers.size();
}

//=============================================================================================================

std::size_t ThreadPool::active_count() const
{
    return m_state->active.load(std::memory_order_acquire);
}

//=============================================================================================================

bool ThreadPool::pin_worker(std::size_t worker, std::size_t core)
{
    if (worker >= m_state->workers.size()) {
        return false;
    }
    return pin_thread(m_state->workers[worker].native_handle(), core);
}

//=============================================================================================================

std::size_t ThreadPool::pin_workers(std::size_t first_core)
{
    std::size_t pinned = 0;
    for (std::size_t w = 0; w < m_state->workers.size(); ++w) {
        pinned += pin_worker(w, first_core + w) ? 1 : 0;
    }
    return pinned;
}

//=============================================================================================================

void ThreadPool::set_spin_duration(std::chrono::microseconds spin)
{
    m_state->spinMicroseconds.store(std::max<std::int64_t>(0, spin.count()), std::memory_order_relaxed);
}

//=============================================================================================================

std::chrono::microseconds ThreadPool::spin_duration() const
{
    return m_state->spin();
}

//=============================================================================================================

void ThreadPool::enqueue(std::function<void()> task)
{
    {
        std::lock_guard<std::mutex> lock(m_state->queueMutex);
        m_state->queue.push_back(std::move(task));
        m_state->active.fetch_add(1, std::memory_order_acq_rel);
        m_state->queued.fetch_add(1, std::memory_order_release);
    }
    m_state->announce();
}

//=============================================================================================================

void ThreadPool::run(std::size_t begin, std::size_t end, std::size_t partitions, RangeFunction function, void* body)
{
    if (end <= begin) {
        return;
    }
    State& state = *m_state;
    const LoopShape shape = loop_shape(end - begin, partitions, state.workers.size() + 1);
    // More loops at once than slots, e.g. deep nesting on many threads: a loop without a slot runs on the caller alone
    LoopSlot* slot = shape.participants > 1 ? state.open_loop(begin, end - begin, shape.partitions, shape.participants, function, body) : nullptr;
    if (slot == nullptr) {
        run_alone(begin, end, shape.partitions, function, body);
        return;
    }

    take_part(*slot, 0);
    if (!spin_until([&] { return slot->finished.load(std::memory_order_acquire) != 0; }, state.spin())) {
        slot->callerSleeps.store(1, std::memory_order_seq_cst);
        while (slot->finished.load(std::memory_order_seq_cst) == 0) {
            slot->finished.wait(0, std::memory_order_acquire);
        }
    }
    State::close_loop(*slot);
}

//=============================================================================================================

bool ThreadPool::run_by(std::size_t begin, std::size_t end, std::size_t partitions, RangeFunction function, void* body,
                        std::chrono::steady_clock::time_point deadline) noexcept MNE_NONBLOCKING
{
    const bool timed = deadline != std::chrono::steady_clock::time_point::max();
    if (end <= begin) {
        return !timed || steady_now() <= deadline;
    }
    State& state = *m_state;
    const LoopShape shape = loop_shape(end - begin, partitions, state.workers.size() + 1);
    LoopSlot* slot = shape.participants > 1 ? state.open_loop(begin, end - begin, shape.partitions, shape.participants, function, body) : nullptr;
    if (slot == nullptr) {
        run_alone(begin, end, shape.partitions, function, body);
        return !timed || steady_now() <= deadline;
    }

    // The caller first works through its own partitions and then through every partition nobody has started; what
    // is left runs on other threads, and the caller waits for it without leaving the core, however late it is: the
    // partitions call the body, which the caller owns
    take_part(*slot, 0);
    while (slot->finished.load(std::memory_order_acquire) == 0) {
        cpu_relax();
    }
    const bool onTime = !timed || steady_now() <= deadline;
    State::close_loop(*slot);
    return onTime;
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

bool mne::pin_current_thread(std::size_t core)
{
#if defined(_WIN32) && defined(_MSC_VER)
    return pin_thread(GetCurrentThread(), core);
#elif defined(_WIN32)
    static_cast<void>(core);
    return false;
#else
    return pin_thread(pthread_self(), core);
#endif
}
