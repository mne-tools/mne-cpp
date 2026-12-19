//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_base_thread_pool.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Tests and benchmarks ThreadPool.
 *
 * A replaced global operator new counts heap allocations, and where the test links the mutex lock counter
 * (macOS and Linux) every pthread_mutex_lock of the process is counted, to prove that parallel loops allocate
 * nothing and take no lock after the first one.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/process.h>
#include <mne/base/string_utils.h>
#include <mne/base/thread_pool.h>
#if defined(_WIN32)
#include <malloc.h>
#elif defined(__linux__)
#include <sys/resource.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <format>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <new>
#include <numeric>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

#if defined(MNE_TEST_MUTEX_LOCK_COUNTER)
extern "C" std::uint64_t mutex_lock_count();
#endif

//=============================================================================================================
// COUNTING ALLOCATOR
//=============================================================================================================

namespace
{
std::atomic<bool> g_countAllocations{false};
std::atomic<std::size_t> g_allocations{0};

void* counted_alloc(std::size_t size, std::size_t alignment)
{
    if (g_countAllocations.load(std::memory_order_relaxed)) {
        g_allocations.fetch_add(1, std::memory_order_relaxed);
    }
    size = size == 0 ? 1 : size;
#if defined(_WIN32)
    // Default-aligned blocks must come from malloc: the DLLs free what they did not allocate with free().
    return alignment <= alignof(std::max_align_t) ? std::malloc(size) : _aligned_malloc(size, alignment);
#else
    if (alignment <= alignof(std::max_align_t)) {
        return std::malloc(size);
    }
    return std::aligned_alloc(alignment, (size + alignment - 1) / alignment * alignment);
#endif
}

void* counted_alloc_or_throw(std::size_t size, std::size_t alignment)
{
    void* p = counted_alloc(size, alignment);
    if (p == nullptr) {
        throw std::bad_alloc();
    }
    return p;
}

void counted_free(void* p) noexcept
{
    std::free(p);
}

void counted_aligned_free(void* p) noexcept
{
#if defined(_WIN32)
    _aligned_free(p);
#else
    std::free(p);
#endif
}
} // namespace

void* operator new(std::size_t size)
{
    return counted_alloc_or_throw(size, alignof(std::max_align_t));
}
void* operator new[](std::size_t size)
{
    return counted_alloc_or_throw(size, alignof(std::max_align_t));
}
void* operator new(std::size_t size, std::align_val_t al)
{
    return counted_alloc_or_throw(size, static_cast<std::size_t>(al));
}
void* operator new[](std::size_t size, std::align_val_t al)
{
    return counted_alloc_or_throw(size, static_cast<std::size_t>(al));
}
void* operator new(std::size_t size, const std::nothrow_t&) noexcept
{
    return counted_alloc(size, alignof(std::max_align_t));
}
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept
{
    return counted_alloc(size, alignof(std::max_align_t));
}
void* operator new(std::size_t size, std::align_val_t al, const std::nothrow_t&) noexcept
{
    return counted_alloc(size, static_cast<std::size_t>(al));
}
void* operator new[](std::size_t size, std::align_val_t al, const std::nothrow_t&) noexcept
{
    return counted_alloc(size, static_cast<std::size_t>(al));
}
void operator delete(void* p) noexcept
{
    counted_free(p);
}
void operator delete[](void* p) noexcept
{
    counted_free(p);
}
void operator delete(void* p, std::size_t) noexcept
{
    counted_free(p);
}
void operator delete[](void* p, std::size_t) noexcept
{
    counted_free(p);
}
void operator delete(void* p, std::align_val_t) noexcept
{
    counted_aligned_free(p);
}
void operator delete[](void* p, std::align_val_t) noexcept
{
    counted_aligned_free(p);
}
void operator delete(void* p, std::size_t, std::align_val_t) noexcept
{
    counted_aligned_free(p);
}
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept
{
    counted_aligned_free(p);
}
void operator delete(void* p, const std::nothrow_t&) noexcept
{
    counted_free(p);
}
void operator delete[](void* p, const std::nothrow_t&) noexcept
{
    counted_free(p);
}
void operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept
{
    counted_aligned_free(p);
}
void operator delete[](void* p, std::align_val_t, const std::nothrow_t&) noexcept
{
    counted_aligned_free(p);
}

//=============================================================================================================
// HELPERS
//=============================================================================================================

namespace
{

constexpr int kBenchItems = 1 << 16;
constexpr const char* kThrowInLoop = "--throw-in-loop";
constexpr const char* kGlobalThreads = "--global-threads";
#ifdef _WIN32
constexpr const char* kSelf = "test_base_thread_pool.exe";
#else
constexpr const char* kSelf = "test_base_thread_pool";
#endif

#if defined(__SANITIZE_THREAD__) || defined(__SANITIZE_ADDRESS__)
constexpr bool kSanitized = true;
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer) || __has_feature(address_sanitizer)
constexpr bool kSanitized = true;
#else
constexpr bool kSanitized = false;
#endif
#else
constexpr bool kSanitized = false;
#endif

#if defined(__has_feature)
#if __has_feature(realtime_sanitizer)
constexpr bool kUnderRealtimeSanitizer = true;
#else
constexpr bool kUnderRealtimeSanitizer = false;
#endif
#else
constexpr bool kUnderRealtimeSanitizer = false;
#endif

/** A few microseconds of floating-point work per item, typical of a per-channel or per-permutation step. */
double work(int i)
{
    double acc = 0.0;
    for (int k = 1; k <= 200; ++k) {
        acc += std::sin(static_cast<double>(i) * 1.0e-3 + static_cast<double>(k));
    }
    return acc;
}

std::atomic<int> g_functionCalls{0};

/** A loop body that is a plain function, not a lambda. */
void count_call(std::size_t /*index*/)
{
    g_functionCalls.fetch_add(1);
}

/** @return The number of mutex locks in the process so far, or -1 where they cannot be counted. */
long long mutex_locks()
{
#if defined(MNE_TEST_MUTEX_LOCK_COUNTER)
    return static_cast<long long>(mutex_lock_count());
#else
    return -1;
#endif
}

/** @return The voluntary context switches of the calling thread so far (it slept or waited), or -1 where unknown. */
/** Whether ThreadSanitizer instruments this build: its runtime takes internal locks that may block. */
constexpr bool thread_sanitizer()
{
#if defined(__SANITIZE_THREAD__)
    return true;
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
    return true;
#else
    return false;
#endif
#else
    return false;
#endif
}

long long voluntary_switches()
{
#if defined(__linux__)
    rusage usage{};
    if (getrusage(RUSAGE_THREAD, &usage) == 0) {
        return usage.ru_nvcsw;
    }
#endif
    return -1;
}

/** More busy threads than cores, until destroyed: an overloaded machine. */
class ArtificialLoad
{
public:
    ArtificialLoad()
    {
        const std::size_t threads = 2 * std::max(1u, std::thread::hardware_concurrency());
        m_threads.reserve(threads);
        for (std::size_t t = 0; t < threads; ++t) {
            m_threads.emplace_back([this] {
                double x = 1.0;
                while (!m_stop.load(std::memory_order_relaxed)) {
                    x = std::sqrt(x + 1.0);
                }
                m_sink.store(x, std::memory_order_relaxed);
            });
        }
    }

    ~ArtificialLoad()
    {
        m_stop.store(true);
        for (std::thread& thread : m_threads) {
            thread.join();
        }
    }

    ArtificialLoad(const ArtificialLoad&) = delete;
    ArtificialLoad& operator=(const ArtificialLoad&) = delete;

private:
    std::atomic<bool> m_stop{false};
    std::atomic<double> m_sink{0.0};
    std::vector<std::thread> m_threads;
};

/** The partition bounds parallel_for_partitions() documents. */
std::size_t expected_first(std::size_t begin, std::size_t count, std::size_t partitions, std::size_t p)
{
    return begin + p * (count / partitions) + std::min(p, count % partitions);
}

/**
 * The pool as it was before the real-time rework (3.0.0 development state of November 2026), kept here as the
 * reference of the offline benchmark: a mutex-guarded task queue, one heap-allocated loop state per parallel_for,
 * guided chunks and a mutex-guarded completion count.
 */
class ReferencePool
{
public:
    explicit ReferencePool(std::size_t threads)
    {
        for (std::size_t i = 0; i < threads; ++i) {
            m_workers.emplace_back([this] {
                for (;;) {
                    std::function<void()> task;
                    {
                        std::unique_lock<std::mutex> lock(m_mutex);
                        m_wake.wait(lock, [this] { return m_stopping || !m_queue.empty(); });
                        if (m_queue.empty()) {
                            return;
                        }
                        task = std::move(m_queue.front());
                        m_queue.pop_front();
                    }
                    task();
                }
            });
        }
    }

    ~ReferencePool()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stopping = true;
        }
        m_wake.notify_all();
        for (std::thread& worker : m_workers) {
            worker.join();
        }
    }

    void parallel_for(std::size_t begin, std::size_t end, const std::function<void(std::size_t)>& body)
    {
        if (end <= begin) {
            return;
        }
        auto loop = std::make_shared<Loop>();
        loop->end = end;
        loop->count = end - begin;
        loop->next = begin;
        const std::size_t helpers = std::min(m_workers.size(), loop->count - 1);
        loop->participants = helpers + 1;
        auto shared = std::make_shared<std::function<void(std::size_t)>>(body);
        for (std::size_t h = 0; h < helpers; ++h) {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_queue.emplace_back([loop, shared] { run_chunks(*loop, *shared); });
            }
            m_wake.notify_one();
        }
        run_chunks(*loop, body);
        std::unique_lock<std::mutex> lock(loop->mutex);
        loop->allDone.wait(lock, [&] { return loop->finished == loop->count; });
    }

private:
    struct Loop
    {
        std::size_t end = 0;
        std::size_t count = 0;
        std::size_t participants = 1;
        std::atomic<std::size_t> next{0};
        std::size_t finished = 0;
        std::mutex mutex;
        std::condition_variable allDone;
    };

    static void run_chunks(Loop& loop, const std::function<void(std::size_t)>& body)
    {
        for (;;) {
            std::size_t first = loop.next.load(std::memory_order_relaxed);
            std::size_t n = 0;
            do {
                if (first >= loop.end) {
                    return;
                }
                n = std::max<std::size_t>(1, (loop.end - first) / (2 * loop.participants));
            } while (!loop.next.compare_exchange_weak(first, first + n, std::memory_order_relaxed));
            for (std::size_t i = first; i < first + n; ++i) {
                body(i);
            }
            std::lock_guard<std::mutex> lock(loop.mutex);
            loop.finished += n;
            if (loop.finished == loop.count) {
                loop.allDone.notify_all();
            }
        }
    }

    std::vector<std::thread> m_workers;
    std::deque<std::function<void()>> m_queue;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_stopping = false;
};

/**
 * @return The median wall times of @p runs calls of @p a and of @p b, in milliseconds. The calls alternate, and so
 * does which of the two goes first, so both see the same load and neither profits from running first.
 */
template<typename A, typename B>
std::pair<double, double> median_ms(int runs, A a, B b)
{
    std::vector<double> timesA;
    std::vector<double> timesB;
    const auto time = [](auto& f) {
        const auto start = std::chrono::steady_clock::now();
        f();
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    };
    for (int r = 0; r < runs; ++r) {
        if (r % 2 == 0) {
            timesA.push_back(time(a));
            timesB.push_back(time(b));
        } else {
            timesB.push_back(time(b));
            timesA.push_back(time(a));
        }
    }
    std::sort(timesA.begin(), timesA.end());
    std::sort(timesB.begin(), timesB.end());
    return {timesA[timesA.size() / 2], timesB[timesB.size() / 2]};
}

/** A 64-tap FIR filter of every channel, the typical offline loop over channels in dsp. */
struct FilterWorkload
{
    static constexpr std::size_t kChannels = 306;
    static constexpr std::size_t kSamples = 20000;
    static constexpr std::size_t kTaps = 64;

    FilterWorkload()
    : input(kChannels * kSamples)
    , output(kChannels * kSamples)
    , taps(kTaps)
    {
        for (std::size_t i = 0; i < input.size(); ++i) {
            input[i] = std::sin(1.0e-3 * static_cast<double>(i)) + 0.1 * std::cos(0.37 * static_cast<double>(i));
        }
        for (std::size_t k = 0; k < kTaps; ++k) {
            taps[k] = 1.0 / static_cast<double>(kTaps);
        }
    }

    void filter(std::size_t channel)
    {
        const double* x = &input[channel * kSamples];
        double* y = &output[channel * kSamples];
        for (std::size_t n = 0; n < kSamples; ++n) {
            double acc = 0.0;
            const std::size_t taps_used = std::min(kTaps, n + 1);
            for (std::size_t k = 0; k < taps_used; ++k) {
                acc += taps[k] * x[n - k];
            }
            y[n] = acc;
        }
    }

    std::vector<double> input;
    std::vector<double> output;
    std::vector<double> taps;
};

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestUtilsThreadPool
 *
 * @brief Tests ThreadPool.
 */
class TestUtilsThreadPool
{
public:
    void submitReturnsResultsAndRunsOnWorkers();
    void submitPropagatesExceptions();
    void parallelForCoversEveryIndexOnce_data();
    void parallelForCoversEveryIndexOnce();
    void partitionBoundsDependOnlyOnTheRange_data();
    void partitionBoundsDependOnlyOnTheRange();
    void fixedReductionIsBitIdenticalAcrossThreadCounts();
    void loopsAllocateNothingAndTakeNoLock();
    void realtimeCallerSpinsPastTheDeadline();
    void realtimeCallerNeverSleepsUnderLoad();
    void throwingBodyTerminates();
    void parallelForNestsWithoutDeadlock();
    void concurrentCallersShareThePool();
    void parallelMapKeepsOrder();
    void functionsAreBodiesToo();
    void pinningIsBestEffort();
    void spinDurationIsAdjustable();
    void destructorRunsQueuedTasks();
    void activeCountTracksQueuedAndRunningTasks();
    void globalPoolUsesEveryCore();
    void globalPoolTakesItsSizeFromTheEnvironment();
    void benchmarkMap();
    void benchmarkAgainstReferencePool();
};

//=============================================================================================================

void TestUtilsThreadPool::submitReturnsResultsAndRunsOnWorkers()
{
    ThreadPool pool(2);
    MNE_COMPARE(pool.thread_count(), std::size_t(2));
    const std::thread::id caller = std::this_thread::get_id();
    auto answer = pool.submit([] { return 6 * 7; });
    auto where = pool.submit([] { return std::this_thread::get_id(); });
    std::atomic<bool> ran{false};
    auto none = pool.submit([&ran] { ran = true; });
    MNE_COMPARE(answer.get(), 42);
    MNE_VERIFY(where.get() != caller);
    none.get();
    MNE_VERIFY(ran);
}

//=============================================================================================================

void TestUtilsThreadPool::submitPropagatesExceptions()
{
    ThreadPool pool(1);
    auto failing = pool.submit([]() -> int { throw std::runtime_error("bad channel"); });
    MNE_VERIFY_THROWS_EXCEPTION(std::runtime_error, static_cast<void>(failing.get()));
    MNE_COMPARE(pool.submit([] { return 1; }).get(), 1); // the worker survived
}

//=============================================================================================================

void TestUtilsThreadPool::parallelForCoversEveryIndexOnce_data()
{
    mne::test::add_column<int>("threads");
    mne::test::add_column<int>("begin");
    mne::test::add_column<int>("end");
    mne::test::add_column<bool>("fixed");
    for (const bool fixed : {false, true}) {
        const char* schedule = fixed ? "fixed" : "guided";
        mne::test::add_row("%s empty", schedule) << 4 << 5 << 5 << fixed;
        mne::test::add_row("%s reversed", schedule) << 4 << 9 << 3 << fixed;
        mne::test::add_row("%s one", schedule) << 4 << 0 << 1 << fixed;
        mne::test::add_row("%s fewer than threads", schedule) << 8 << 10 << 13 << fixed;
        mne::test::add_row("%s many", schedule) << 4 << 0 << 100003 << fixed;
        mne::test::add_row("%s single thread", schedule) << 1 << 0 << 1000 << fixed;
    }
}

//=============================================================================================================

void TestUtilsThreadPool::parallelForCoversEveryIndexOnce()
{
    MNE_FETCH(int, threads);
    MNE_FETCH(int, begin);
    MNE_FETCH(int, end);
    MNE_FETCH(bool, fixed);
    ThreadPool pool(static_cast<std::size_t>(threads));
    const std::size_t count = end > begin ? static_cast<std::size_t>(end - begin) : 0;
    std::vector<std::atomic<int>> hits(count + 1);
    for (int round = 0; round < 3; ++round) {
        for (auto& hit : hits) {
            hit = 0;
        }
        pool.parallel_for(
            static_cast<std::size_t>(begin), static_cast<std::size_t>(end),
            [&](std::size_t i) { hits[i - static_cast<std::size_t>(begin)].fetch_add(1); },
            fixed ? ThreadPool::Schedule::Fixed : ThreadPool::Schedule::Guided);
        for (std::size_t i = 0; i < count; ++i) {
            MNE_COMPARE(hits[i].load(), 1);
        }
        MNE_COMPARE(hits[count].load(), 0);
    }
}

//=============================================================================================================

void TestUtilsThreadPool::partitionBoundsDependOnlyOnTheRange_data()
{
    mne::test::add_column<int>("threads");
    mne::test::add_column<int>("begin");
    mne::test::add_column<int>("count");
    mne::test::add_column<int>("partitions");
    mne::test::new_row("uneven") << 4 << 10 << 1003 << 7;
    mne::test::new_row("more partitions than threads") << 2 << 0 << 100000 << 64;
    mne::test::new_row("more partitions than indices") << 4 << 3 << 5 << 8;
    mne::test::new_row("one partition") << 4 << 0 << 50 << 1;
    mne::test::new_row("one per participant") << 3 << 0 << 1000 << 0;
}

//=============================================================================================================

void TestUtilsThreadPool::partitionBoundsDependOnlyOnTheRange()
{
    MNE_FETCH(int, threads);
    MNE_FETCH(int, begin);
    MNE_FETCH(int, count);
    MNE_FETCH(int, partitions);
    ThreadPool pool(static_cast<std::size_t>(threads));
    const std::size_t q = partitions == 0 ? pool.thread_count() + 1 : static_cast<std::size_t>(partitions);
    const auto first = static_cast<std::size_t>(begin);
    const auto n = static_cast<std::size_t>(count);

    // The loop of a real-time caller, with a deadline, has the same partitions
    for (const bool realtime : {false, true}) {
        std::vector<std::atomic<int>> calls(q);
        std::vector<std::size_t> starts(q, 0);
        std::vector<std::size_t> stops(q, 0);
        const auto body = [&](std::size_t p, std::size_t from, std::size_t to) {
            calls[p].fetch_add(1);
            starts[p] = from;
            stops[p] = to;
        };
        if (realtime) {
            MNE_VERIFY(pool.parallel_for_partitions(first, first + n, static_cast<std::size_t>(partitions), body, std::chrono::steady_clock::time_point::max()));
        } else {
            pool.parallel_for_partitions(first, first + n, static_cast<std::size_t>(partitions), body);
        }
        for (std::size_t p = 0; p < q; ++p) {
            const std::size_t from = expected_first(first, n, q, p);
            const std::size_t to = expected_first(first, n, q, p + 1);
            if (from == to) {
                MNE_COMPARE(calls[p].load(), 0); // empty partitions are skipped
            } else {
                MNE_COMPARE(calls[p].load(), 1);
                MNE_COMPARE(starts[p], from);
                MNE_COMPARE(stops[p], to);
            }
        }
    }
}

//=============================================================================================================

void TestUtilsThreadPool::fixedReductionIsBitIdenticalAcrossThreadCounts()
{
    // Values over many orders of magnitude, so the result depends on the order of the additions
    constexpr std::size_t kCount = 1000003;
    constexpr std::size_t kPartitions = 64;
    std::vector<double> data(kCount);
    for (std::size_t i = 0; i < kCount; ++i) {
        data[i] = std::sin(0.37 * static_cast<double>(i)) * std::exp(0.3 * static_cast<double>(i % 97));
    }
    const auto reduce = [&](ThreadPool& pool, bool realtime) {
        std::vector<double> partial(kPartitions, 0.0);
        const auto body = [&](std::size_t p, std::size_t first, std::size_t last) {
            double sum = 0.0;
            for (std::size_t i = first; i < last; ++i) {
                sum += data[i];
            }
            partial[p] = sum;
        };
        if (realtime) {
            static_cast<void>(pool.parallel_for_partitions(0, kCount, kPartitions, body, std::chrono::steady_clock::time_point::max()));
        } else {
            pool.parallel_for_partitions(0, kCount, kPartitions, body);
        }
        return std::accumulate(partial.begin(), partial.end(), 0.0);
    };

    // The serial reference adds the same partitions in the same order
    double reference = 0.0;
    for (std::size_t p = 0; p < kPartitions; ++p) {
        double sum = 0.0;
        for (std::size_t i = expected_first(0, kCount, kPartitions, p); i < expected_first(0, kCount, kPartitions, p + 1); ++i) {
            sum += data[i];
        }
        reference += sum;
    }
    for (const std::size_t threads : {std::size_t{1}, std::size_t{2}, std::size_t{4}, std::size_t{8}}) {
        ThreadPool pool(threads);
        for (int round = 0; round < 6; ++round) {
            // Offline and real-time callers alternate
            const double total = reduce(pool, round % 2 == 1);
            MNE_VERIFY2(std::bit_cast<std::uint64_t>(total) == std::bit_cast<std::uint64_t>(reference),
                        std::format("{} threads: {:.17g} != {:.17g}", threads, total, reference));
        }
    }
}

//=============================================================================================================

void TestUtilsThreadPool::loopsAllocateNothingAndTakeNoLock()
{
    // The counting hook sees allocations made inside mne_base, so a pool's construction is counted
    g_allocations = 0;
    g_countAllocations = true;
    auto probe = std::make_unique<ThreadPool>(2);
    g_countAllocations = false;
    MNE_VERIFY(g_allocations.load() > 0);
    probe.reset();

    const long long lockProbe = mutex_locks();
    {
        std::mutex m;
        std::lock_guard<std::mutex> lock(m);
    }
    const bool locksCounted = lockProbe >= 0 && mutex_locks() > lockProbe;

    ThreadPool pool(4);
    std::vector<double> out(4096, 0.0);
    std::vector<double> partial(16, 0.0);
    double scale = 0.5;
    double offset = 1.0;
    const auto loops = [&] {
        for (int k = 0; k < 200; ++k) {
            // A body that captures more than a std::function stores inline
            pool.parallel_for(0, out.size(), [&out, &scale, &offset, &partial, k](std::size_t i) {
                out[i] = scale * static_cast<double>(i) + offset + partial[0] * static_cast<double>(k);
            });
            pool.parallel_for(0, out.size(), [&](std::size_t i) { out[i] += 1.0; }, ThreadPool::Schedule::Fixed);
            pool.parallel_for_partitions(0, out.size(), partial.size(), [&](std::size_t p, std::size_t first, std::size_t last) {
                double sum = 0.0;
                for (std::size_t i = first; i < last; ++i) {
                    sum += out[i];
                }
                partial[p] = sum * 1.0e-300;
            });
            static_cast<void>(pool.parallel_for_partitions(
                0, out.size(), partial.size(),
                [&](std::size_t p, std::size_t first, std::size_t last) {
                    for (std::size_t i = first; i < last; ++i) {
                        out[i] -= partial[p];
                    }
                },
                std::chrono::steady_clock::now() + std::chrono::seconds(10)));
        }
    };

    for (const long long spin : {0LL, 50LL, 2000LL}) {
        pool.set_spin_duration(std::chrono::microseconds(spin));
        loops(); // warm-up
        // Idle workers asleep before the measured loops start exercise the wake-up through the atomic wait
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        const long long locksBefore = mutex_locks();
        g_allocations = 0;
        g_countAllocations = true;
        loops();
        g_countAllocations = false;
        const long long locksAfter = mutex_locks();
        MNE_COMPARE(g_allocations.load(), std::size_t(0));
        if (locksCounted) {
            MNE_COMPARE(locksAfter - locksBefore, 0LL);
        }
    }
    if (!locksCounted) {
        std::printf("Mutex locks are not counted on this platform; the loop path holds no mutex by construction.\n");
    }
}

//=============================================================================================================

void TestUtilsThreadPool::realtimeCallerSpinsPastTheDeadline()
{
    using Clock = std::chrono::steady_clock;
    ThreadPool pool(1);
    const std::thread::id caller = std::this_thread::get_id();

    // Partition 0 is the caller's, partition 1 the worker's. The caller holds on to its own partition until the
    // worker has started the other one, so the worker runs it, past the deadline, while the caller waits
    std::atomic<bool> workerStarted{false};
    std::array<std::thread::id, 2> where{};
    const auto body = [&](std::size_t p, std::size_t, std::size_t) {
        where[p] = std::this_thread::get_id();
        const auto until = Clock::now() + (p == 0 ? std::chrono::milliseconds(5000) : std::chrono::milliseconds(30));
        if (p == 1) {
            workerStarted.store(true);
        }
        while (Clock::now() < until && (p == 1 || !workerStarted.load())) {
        }
    };
    const long long switchesBefore = voluntary_switches();
    const auto start = Clock::now();
    const bool onTime = pool.parallel_for_partitions(0, 2, 2, body, start + std::chrono::milliseconds(2));
    const auto took = Clock::now() - start;
    const long long switchesAfter = voluntary_switches();
    MNE_VERIFY(workerStarted.load());
    MNE_VERIFY(where[0] == caller);
    MNE_VERIFY(where[1] != caller);
    MNE_VERIFY(!onTime);
    MNE_VERIFY(took >= std::chrono::milliseconds(30)); // it did not leave before the worker returned
    if (switchesBefore >= 0 && !thread_sanitizer()) {
        // Spinning, never sleeping: the scheduler may take the core away, but the caller never gives it up. Under
        // ThreadSanitizer its runtime's own locks may block the instrumented atomics, so the count says nothing
        // about the pool there; RealtimeSanitizer checks the wait for blocking calls instead
        MNE_COMPARE(switchesAfter - switchesBefore, 0LL);
    }

    // On time, and without a deadline, which needs no clock
    std::atomic<int> calls{0};
    const auto count = [&](std::size_t, std::size_t first, std::size_t last) {
        calls.fetch_add(static_cast<int>(last - first));
    };
    MNE_VERIFY(pool.parallel_for_partitions(0, 100, 4, count, Clock::now() + std::chrono::seconds(10)));
    MNE_VERIFY(pool.parallel_for_partitions(0, 100, 4, count, Clock::time_point::max()));
    MNE_COMPARE(calls.load(), 200);
    MNE_VERIFY(!pool.parallel_for_partitions(0, 0, 4, count, Clock::now() - std::chrono::seconds(1))); // empty, but too late
}

//=============================================================================================================

void TestUtilsThreadPool::realtimeCallerNeverSleepsUnderLoad()
{
    // Workers that sleep between loops at once (spin 0) are woken for every loop, on a machine with more busy
    // threads than cores, where they are often descheduled in the middle of a partition. Under RealtimeSanitizer
    // the caller's wait is checked for sleeping, yielding and every other blocking call.
    ThreadPool pool(3);
    pool.set_spin_duration(std::chrono::microseconds(0));
    constexpr std::size_t kCount = 4096;
    constexpr std::size_t kPartitions = 8;
    std::vector<double> data(kCount);
    for (std::size_t i = 0; i < kCount; ++i) {
        data[i] = std::cos(0.1 * static_cast<double>(i)) * static_cast<double>(i % 13);
    }
    std::array<double, kPartitions> partial{};
    const auto body = [&](std::size_t p, std::size_t first, std::size_t last) {
        double sum = 0.0;
        for (std::size_t i = first; i < last; ++i) {
            sum += data[i];
        }
        partial[p] = sum;
    };
    pool.parallel_for_partitions(0, kCount, kPartitions, body);
    const std::array<double, kPartitions> reference = partial;

    const ArtificialLoad load;
    const long long switchesBefore = voluntary_switches();
    for (int loop = 0; loop < 500; ++loop) {
        partial.fill(0.0);
        static_cast<void>(pool.parallel_for_partitions(0, kCount, kPartitions, body, std::chrono::steady_clock::time_point::max()));
        for (std::size_t p = 0; p < kPartitions; ++p) {
            if (std::bit_cast<std::uint64_t>(partial[p]) != std::bit_cast<std::uint64_t>(reference[p])) {
                MNE_FAIL(std::format("loop {}, partition {} differs from the reference", loop, p));
            }
        }
    }
    const long long switchesAfter = voluntary_switches();
    // Under RealtimeSanitizer every allowed wake-up is matched against the suppressions by symbolizing its stack
    // through a pipe to llvm-symbolizer, which switches context; there the sanitizer itself checks the wait instead.
    // ThreadSanitizer and AddressSanitizer runtimes wait on internal locks of their own, so only plain builds count.
    if (switchesBefore >= 0 && !kUnderRealtimeSanitizer && !kSanitized) {
        MNE_COMPARE(switchesAfter - switchesBefore, 0LL);
    }
}

//=============================================================================================================

void TestUtilsThreadPool::throwingBodyTerminates()
{
#if defined(__EMSCRIPTEN__)
    MNE_SKIP("No child processes in WebAssembly.");
#else
    // Like the function of a std::thread: an exception that leaves a loop body ends the program
    mne::ProcessOptions options;
    options.timeout = std::chrono::milliseconds(30000);
    const mne::ProcessResult child = mne::run_process(mne::executable_dir() / kSelf, std::vector<std::string>{std::string(kThrowInLoop)}, options);
    MNE_VERIFY(child.started && !child.timed_out);
    MNE_COMPARE(child.crashed, false);
    MNE_COMPARE(child.exit_code, 3);
#endif
}

//=============================================================================================================

void TestUtilsThreadPool::parallelForNestsWithoutDeadlock()
{
    // Each outer item occupies a worker and starts an inner loop on the same pool; the callers work through it.
    ThreadPool pool(2);
    std::atomic<int> total{0};
    pool.parallel_for(0, 8, [&](std::size_t) { pool.parallel_for(0, 50, [&](std::size_t) { total.fetch_add(1); }); });
    MNE_COMPARE(total.load(), 8 * 50);

    total = 0;
    pool.parallel_for_partitions(0, 8, 8, [&](std::size_t, std::size_t first, std::size_t last) {
        for (std::size_t i = first; i < last; ++i) {
            pool.parallel_for(0, 50, [&](std::size_t) { total.fetch_add(1); }, ThreadPool::Schedule::Fixed);
        }
    });
    MNE_COMPARE(total.load(), 8 * 50);

    auto nested = pool.submit([&pool] { return pool.parallel_map(std::vector<int>{1, 2, 3}, [](int v) { return v * v; }); });
    MNE_COMPARE(nested.get(), (std::vector<int>{1, 4, 9}));
}

//=============================================================================================================

void TestUtilsThreadPool::concurrentCallersShareThePool()
{
    // More loops at once than the pool has slots (three levels deep on eight threads): those without a slot run on
    // their caller alone, and every loop still covers its range once
    ThreadPool pool(2);
    pool.set_spin_duration(std::chrono::microseconds(0));
    constexpr int kCallers = 8;
    std::vector<std::thread> callers;
    callers.reserve(kCallers);
    std::vector<long long> sums(kCallers, 0);
    for (int c = 0; c < kCallers; ++c) {
        callers.emplace_back([&pool, &sums, c] {
            for (int round = 0; round < 50; ++round) {
                std::atomic<long long> sum{0};
                pool.parallel_for(
                    0, 4,
                    [&](std::size_t a) {
                        pool.parallel_for(0, 4, [&](std::size_t b) {
                            pool.parallel_for_partitions(0, 10, 3, [&](std::size_t, std::size_t first, std::size_t last) {
                                for (std::size_t i = first; i < last; ++i) {
                                    sum.fetch_add(static_cast<long long>(a) * 100 + static_cast<long long>(b) * 10 + static_cast<long long>(i));
                                }
                            });
                        });
                    },
                    round % 2 == 0 ? ThreadPool::Schedule::Guided : ThreadPool::Schedule::Fixed);
                sums[static_cast<std::size_t>(c)] += sum.load();
            }
        });
    }
    for (std::thread& caller : callers) {
        caller.join();
    }
    long long perRound = 0;
    for (long long a = 0; a < 4; ++a) {
        for (long long b = 0; b < 4; ++b) {
            for (long long i = 0; i < 10; ++i) {
                perRound += a * 100 + b * 10 + i;
            }
        }
    }
    for (const long long sum : sums) {
        MNE_COMPARE(sum, 50 * perRound);
    }
}

//=============================================================================================================

void TestUtilsThreadPool::parallelMapKeepsOrder()
{
    ThreadPool pool(4);
    std::vector<int> input(10000);
    std::iota(input.begin(), input.end(), 0);
    const std::vector<double> mapped = pool.parallel_map(input, [](int v) { return 0.5 * v; });
    MNE_COMPARE(mapped.size(), input.size());
    for (std::size_t i = 0; i < input.size(); ++i) {
        MNE_COMPARE(mapped[i], 0.5 * static_cast<double>(input[i]));
    }
    MNE_VERIFY(pool.parallel_map(std::vector<int>{}, [](int v) { return v; }).empty());
}

//=============================================================================================================

void TestUtilsThreadPool::functionsAreBodiesToo()
{
    ThreadPool pool(4);
    g_functionCalls = 0;
    pool.parallel_for(0, 100, count_call);
    pool.parallel_for(0, 100, &count_call, ThreadPool::Schedule::Fixed);
    const std::function<void(std::size_t)> wrapped = count_call;
    pool.parallel_for(0, 100, wrapped);
    MNE_COMPARE(g_functionCalls.load(), 300);
}

//=============================================================================================================

void TestUtilsThreadPool::pinningIsBestEffort()
{
    ThreadPool pool(2);
    MNE_VERIFY(!pool.pin_worker(2, 0)); // no such worker
#if defined(__linux__) && !defined(__ANDROID__)
    // Linux pins for real, to any core the process may run on
    MNE_VERIFY(pool.pin_worker(0, 0) || pool.pin_worker(0, 1));
    MNE_VERIFY(pin_current_thread(0) || pin_current_thread(1));
    MNE_VERIFY(!pool.pin_worker(0, 1U << 20)); // no such core
#else
    const std::size_t pinned = pool.pin_workers();
    MNE_VERIFY(pinned <= pool.thread_count());
    std::printf("Pinned %zu of %zu workers; the calling thread %s.\n", pinned, pool.thread_count(), pin_current_thread(0) ? "too" : "not");
#endif
    // Pinned or not, loops run as before
    std::atomic<int> total{0};
    pool.parallel_for(0, 1000, [&](std::size_t) { total.fetch_add(1); });
    MNE_COMPARE(total.load(), 1000);
}

//=============================================================================================================

void TestUtilsThreadPool::spinDurationIsAdjustable()
{
    ThreadPool pool(2);
    MNE_COMPARE(pool.spin_duration(), std::chrono::microseconds(50));
    pool.set_spin_duration(std::chrono::microseconds(500));
    MNE_COMPARE(pool.spin_duration(), std::chrono::microseconds(500));
    pool.set_spin_duration(std::chrono::microseconds(-1));
    MNE_COMPARE(pool.spin_duration(), std::chrono::microseconds(0));

    // Workers that sleep wake up for the next loop
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    std::vector<std::thread::id> where(64);
    pool.parallel_for(0, where.size(), [&](std::size_t i) {
        where[i] = std::this_thread::get_id();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    });
    std::sort(where.begin(), where.end());
    MNE_VERIFY(std::unique(where.begin(), where.end()) - where.begin() >= 2);
}

//=============================================================================================================

void TestUtilsThreadPool::destructorRunsQueuedTasks()
{
    std::atomic<int> done{0};
    {
        ThreadPool pool(1);
        for (int i = 0; i < 20; ++i) {
            pool.submit([&done] {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                done.fetch_add(1);
            });
        }
    }
    MNE_COMPARE(done.load(), 20);
}

//=============================================================================================================

void TestUtilsThreadPool::activeCountTracksQueuedAndRunningTasks()
{
    ThreadPool pool(1);
    MNE_COMPARE(pool.active_count(), std::size_t(0));
    std::promise<void> gate;
    std::shared_future<void> open = gate.get_future().share();
    std::future<void> running = pool.submit([open] { open.wait(); });
    std::future<void> queued = pool.submit([] {});
    MNE_COMPARE(pool.active_count(), std::size_t(2));
    gate.set_value();
    running.get();
    queued.get();
    MNE_TRY_COMPARE(pool.active_count(), std::size_t(0));
}

//=============================================================================================================

void TestUtilsThreadPool::globalPoolUsesEveryCore()
{
    if (!mne::test::environment_variable("MNE_CPP_THREADS").empty()) {
        MNE_SKIP("MNE_CPP_THREADS sizes the global pool of this run.");
    }
    const std::size_t cores = std::max(1u, std::thread::hardware_concurrency());
    MNE_COMPARE(ThreadPool::global().thread_count(), cores);
    MNE_COMPARE(&ThreadPool::global(), &ThreadPool::global());
    MNE_COMPARE(ThreadPool(0).thread_count(), cores);
}

//=============================================================================================================

void TestUtilsThreadPool::globalPoolTakesItsSizeFromTheEnvironment()
{
#if defined(__EMSCRIPTEN__)
    MNE_SKIP("No child processes in WebAssembly.");
#else
    // The global pool is made once per process: each value is read by a child of its own, which runs a loop on it
    const std::string cores = std::to_string(std::max(1u, std::thread::hardware_concurrency()));
    const std::vector<std::pair<std::string, std::string>> cases{{"1", "1"}, {"2", "2"}, {"3", "3"}, {"0", cores}, {"-2", cores}, {"two", cores}, {"2x", cores}, {"1025", cores}, {"", cores}};
    for (const auto& [value, threads] : cases) {
        mne::ProcessOptions options;
        options.timeout = std::chrono::milliseconds(30000);
        options.environment = {{"MNE_CPP_THREADS", value}};
        const mne::ProcessResult child = mne::run_process(mne::executable_dir() / kSelf, std::vector<std::string>{std::string(kGlobalThreads)}, options);
        MNE_VERIFY2(child.ok(), ("MNE_CPP_THREADS=" + value + ": " + child.std_err).c_str());
        MNE_COMPARE(std::string(mne::trimmed(child.std_out)), threads);
    }
#endif
}

//=============================================================================================================

void TestUtilsThreadPool::benchmarkMap()
{
    std::vector<int> input(kBenchItems);
    std::iota(input.begin(), input.end(), 0);
    std::vector<double> out;

    {
        out = ThreadPool::global().parallel_map(input, work);
    }
    MNE_COMPARE(out.size(), input.size());
    MNE_COMPARE(out[1234], work(1234));
}

//=============================================================================================================

void TestUtilsThreadPool::benchmarkAgainstReferencePool()
{
    if (kSanitized) {
        MNE_SKIP("Timings under a sanitizer say nothing.");
    }
    // Offline users must not be slower than with the previous pool; the numbers are printed, not asserted, since
    // other processes share the machine
    const std::size_t threads = std::max(1u, std::thread::hardware_concurrency());
    ThreadPool pool(threads);
    ReferencePool reference(threads);
    FilterWorkload filter;
    std::vector<double> expected;
    {
        for (std::size_t c = 0; c < FilterWorkload::kChannels; ++c) {
            filter.filter(c);
        }
        expected = filter.output;
    }
    const auto filterAll = [&filter](auto& p) {
        p.parallel_for(0, FilterWorkload::kChannels, [&filter](std::size_t c) { filter.filter(c); });
    };
    const auto [filterOld, filterNew] = median_ms(10, [&] { filterAll(reference); }, [&] { filterAll(pool); });
    MNE_VERIFY(filter.output == expected);

    // Many small loops in a row, as in blocked linear algebra or per-block processing
    std::vector<double> small(256, 0.0);
    const auto smallLoops = [&small](auto& p) {
        for (int k = 0; k < 2000; ++k) {
            p.parallel_for(0, small.size(), [&small, k](std::size_t i) {
                double v = small[i];
                for (int r = 0; r < 20; ++r) {
                    v = std::sqrt(v + static_cast<double>(k + r));
                }
                small[i] = v;
            });
        }
    };
    const auto [smallOld, smallNew] = median_ms(6, [&] { smallLoops(reference); }, [&] { smallLoops(pool); });

    std::printf("ThreadPool benchmark on %zu threads (median wall time, ms):\n", threads);
    std::printf("  FIR filter, %zu channels x %zu samples x %zu taps: previous pool %.2f, real-time pool %.2f\n", FilterWorkload::kChannels,
                FilterWorkload::kSamples, FilterWorkload::kTaps, filterOld, filterNew);
    std::printf("  2000 loops of 256 small items:                   previous pool %.2f, real-time pool %.2f\n", smallOld, smallNew);
    std::fflush(stdout);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    if (argc > 1 && std::strcmp(argv[1], kThrowInLoop) == 0) {
        // The child of throwingBodyTerminates: a distinct exit code shows that std::terminate ran
        std::set_terminate([] { std::_Exit(3); });
        ThreadPool pool(2);
        pool.parallel_for(0, 100, [](std::size_t i) {
            if (i == 50) {
                throw std::out_of_range("index 50");
            }
        });
        return 0;
    }
    if (argc > 1 && std::strcmp(argv[1], kGlobalThreads) == 0) {
        // The child of globalPoolTakesItsSizeFromTheEnvironment: the workers of the global pool, after a loop on it
        std::atomic<std::size_t> sum{0};
        ThreadPool::global().parallel_for(0, 1000, [&sum](std::size_t i) { sum += i; });
        std::printf("%zu\n", sum == 499500 ? ThreadPool::global().thread_count() : 0);
        return 0;
    }
    using MneTestSuite = TestUtilsThreadPool;
    return mne::test::run<TestUtilsThreadPool>("TestUtilsThreadPool", {MNE_TEST(submitReturnsResultsAndRunsOnWorkers), MNE_TEST(submitPropagatesExceptions), MNE_TEST_DATA(parallelForCoversEveryIndexOnce), MNE_TEST_DATA(partitionBoundsDependOnlyOnTheRange), MNE_TEST(fixedReductionIsBitIdenticalAcrossThreadCounts), MNE_TEST(loopsAllocateNothingAndTakeNoLock), MNE_TEST(realtimeCallerSpinsPastTheDeadline), MNE_TEST(realtimeCallerNeverSleepsUnderLoad), MNE_TEST(throwingBodyTerminates), MNE_TEST(parallelForNestsWithoutDeadlock), MNE_TEST(concurrentCallersShareThePool), MNE_TEST(parallelMapKeepsOrder), MNE_TEST(functionsAreBodiesToo), MNE_TEST(pinningIsBestEffort), MNE_TEST(spinDurationIsAdjustable), MNE_TEST(destructorRunsQueuedTasks), MNE_TEST(activeCountTracksQueuedAndRunningTasks), MNE_TEST(globalPoolUsesEveryCore), MNE_TEST(globalPoolTakesItsSizeFromTheEnvironment), MNE_TEST(benchmarkMap), MNE_TEST(benchmarkAgainstReferencePool)}, argc, argv);
}
