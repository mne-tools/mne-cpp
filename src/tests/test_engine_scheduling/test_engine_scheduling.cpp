//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_engine_scheduling.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests of the engine's scheduling: the acceptance of T14.4b.
 *
 * Worker teams and parallel chains give results bit-identical to the sequential schedule, and process() allocates
 * nothing on any thread; two sources are aligned nominally and by their clocks; overload degrades the lowest levels
 * first and never a source or an essential node; the watchdog bypasses or stops a node that overruns and reports a
 * node that hangs, without blocking the others when it is isolated.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/acq/stream_timebase.h>
#include <mne/base/denormal_flush.h>
#include <mne/base/thread_pool.h>
#include <mne/core/info.h>
#include <mne/dsp/filter/iir_filter.h>
#include <mne/engine/block_executor.h>
#include <mne/engine/compiled_graph.h>
#include <mne/engine/execution_event.h>
#include <mne/engine/node.h>
#include <mne/engine/node_policy.h>
#include <mne/engine/nodes/evoked_stream.h>
#include <mne/engine/nodes/filter_stream.h>
#include <mne/engine/nodes/recording_source.h>
#include <mne/io/fiff/fiff_raw_io.h>
#if defined(__APPLE__)
#include <malloc/malloc.h>
#endif
#include <mne/base/string_utils.h>
#include <mne/base/json.h>
#include <mne/base/log.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <new>
#include <optional>
#include <string_view>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include <format>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;
using namespace std::chrono_literals;

//=============================================================================================================
// ALLOCATION COUNTER
//=============================================================================================================

// Counts heap allocations of every thread while it is switched on. Every platform counts operator new; macOS and
// glibc also count malloc, calloc and realloc, which is what Eigen allocates with. Sanitizers bring their own
// allocator, so under them only operator new is counted.

#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define MNE_TEST_SANITIZED 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define MNE_TEST_SANITIZED 1
#endif

namespace
{

std::atomic<bool> g_counting{false};
std::atomic<std::uint64_t> g_allocations{0};

void note_allocation() noexcept
{
    if (g_counting.load(std::memory_order_relaxed)) {
        g_allocations.fetch_add(1, std::memory_order_relaxed);
    }
}

/** Counts the allocations of every thread (the caller, the pool's workers, isolated threads) from construction to stop(). */
class AllocationScope
{
public:
    AllocationScope()
    {
        g_allocations.store(0);
        g_counting.store(true);
    }
    ~AllocationScope()
    {
        stop();
    }
    std::uint64_t stop()
    {
        g_counting.store(false);
        return g_allocations.load();
    }
};

} // namespace

#if defined(__APPLE__) && !defined(MNE_TEST_SANITIZED)
extern "C" {
typedef void(malloc_logger_t)(std::uint32_t type, std::uintptr_t arg1, std::uintptr_t arg2, std::uintptr_t arg3, std::uintptr_t result,
                              std::uint32_t num_hot_frames_to_skip);
extern malloc_logger_t* malloc_logger;
}
namespace
{
void count_malloc(std::uint32_t type, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uint32_t)
{
    constexpr std::uint32_t kAllocate = 2; // MALLOC_LOG_TYPE_ALLOCATE
    if ((type & kAllocate) != 0) {
        note_allocation();
    }
}
void install_malloc_hook()
{
    malloc_logger = &count_malloc;
}
constexpr bool kMallocCounted = true;
} // namespace
#elif defined(__GLIBC__) && !defined(MNE_TEST_SANITIZED)
extern "C" {
void* __libc_malloc(std::size_t size);
void* __libc_calloc(std::size_t count, std::size_t size);
void* __libc_realloc(void* pointer, std::size_t size);
void __libc_free(void* pointer);

void* malloc(std::size_t size)
{
    note_allocation();
    return __libc_malloc(size);
}
void* calloc(std::size_t count, std::size_t size)
{
    note_allocation();
    return __libc_calloc(count, size);
}
void* realloc(void* pointer, std::size_t size)
{
    note_allocation();
    return __libc_realloc(pointer, size);
}
void free(void* pointer)
{
    __libc_free(pointer);
}
}
namespace
{
void install_malloc_hook()
{
}
constexpr bool kMallocCounted = true;
} // namespace
#else
namespace
{
void install_malloc_hook()
{
}
constexpr bool kMallocCounted = false;
} // namespace
#endif

namespace
{

void* counted_alloc(std::size_t size)
{
    note_allocation();
    if (void* p = std::malloc(size == 0 ? 1 : size)) {
        return p;
    }
    throw std::bad_alloc();
}

void counted_free(void* pointer) noexcept
{
    std::free(pointer);
}

} // namespace

// Default-aligned blocks come from malloc, so a library that frees them with free() stays correct
void* operator new(std::size_t size)
{
    return counted_alloc(size);
}

void* operator new[](std::size_t size)
{
    return counted_alloc(size);
}

void operator delete(void* pointer) noexcept
{
    counted_free(pointer);
}

void operator delete[](void* pointer) noexcept
{
    counted_free(pointer);
}

void operator delete(void* pointer, std::size_t) noexcept
{
    counted_free(pointer);
}

void operator delete[](void* pointer, std::size_t) noexcept
{
    counted_free(pointer);
}


//=============================================================================================================
// HELPERS
//=============================================================================================================

namespace
{

/** Index of the stimulus channel STI 014. */
int trigger_row(const Info& info)
{
    for (int row = 0; row < std::ssize(info.chs); ++row) {
        if (info.ch_names[static_cast<std::size_t>(row)] == "STI 014") {
            return row;
        }
    }
    return -1;
}

/** The event codes of the onsets on @p row, as EvokedStream finds them. */
std::vector<int> event_codes(const MatrixXd& data, int row)
{
    std::set<int> codes;
    for (Index t = 1; t < data.cols(); ++t) {
        if (data(row, t - 1) < 0.5 && data(row, t) >= 0.5) {
            codes.insert(static_cast<int>(std::lround(data(row, t))));
        }
    }
    return {codes.begin(), codes.end()};
}

/** Whether @p a and @p b hold the same doubles bit for bit. */
bool same_bits(const Eigen::Ref<const Eigen::MatrixXd>& a, const Eigen::Ref<const Eigen::MatrixXd>& b)
{
    if (a.rows() != b.rows() || a.cols() != b.cols()) {
        return false;
    }
    for (Eigen::Index c = 0; c < a.cols(); ++c) {
        for (Eigen::Index r = 0; r < a.rows(); ++r) {
            if (std::bit_cast<std::uint64_t>(a(r, c)) != std::bit_cast<std::uint64_t>(b(r, c))) {
                return false;
            }
        }
    }
    return true;
}

/** Whether two evoked sets hold the same responses bit for bit. */
bool bit_identical(const EvokedSet& a, const EvokedSet& b)
{
    if (a.evoked.size() != b.evoked.size() || a.evoked.empty()) {
        return false;
    }
    for (std::size_t i = 0; i < a.evoked.size(); ++i) {
        if (a.evoked[i].nave != b.evoked[i].nave || !same_bits(a.evoked[i].data, b.evoked[i].data)) {
            return false;
        }
    }
    return true;
}

/** Channels by samples at @p sfreq; row c, column t holds t + 1000 c, so a value tells its sample. */
std::shared_ptr<RecordingSource> ramp(Index samples, double sfreq, Index channels = 1)
{
    MatrixXd data(channels, samples);
    for (Index t = 0; t < samples; ++t) {
        for (Index c = 0; c < channels; ++c) {
            data(c, t) = static_cast<double>(t) + 1000.0 * static_cast<double>(c);
        }
    }
    return std::make_shared<RecordingSource>(std::move(data), nullptr, sfreq);
}

/** Spins for @p duration, as a node that computes would. */
void spin_for(std::chrono::nanoseconds duration) noexcept
{
    const auto until = std::chrono::steady_clock::now() + duration;
    while (std::chrono::steady_clock::now() < until) {
    }
}

/** A sink that records, per block, its first sample, its length and the value of row 0, column 0. */
class Probe : public Node
{
public:
    NodeSpec spec() const override
    {
        return {.type = "test_probe", .inputs = {"in"}, .outputs = {}};
    }
    EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> /*inputs*/, Index /*max_samples*/) override
    {
        firsts.assign(4096, 0);
        sizes.assign(4096, 0);
        values.assign(4096, 0.0);
        count = 0;
        return std::vector<SignalInfo>{};
    }
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept override
    {
        if (count < firsts.size()) {
            firsts[count] = inputs.front().first_sample();
            sizes[count] = inputs.front().samples();
            values[count] = inputs.front().samples() > 0 ? inputs.front().data()(0, 0) : -1.0;
            ++count;
        }
        return {};
    }
    void reset() noexcept override
    {
        count = 0;
    }
    std::vector<std::uint64_t> firsts;
    std::vector<Index> sizes;
    std::vector<double> values;
    std::size_t count = 0;
};

/** Writes its input times a factor; spins for busy in calls [busy_from, busy_to], hangs at call hang_at until released. */
class WorkNode : public Node
{
public:
    NodeSpec spec() const override
    {
        return {.type = "test_work", .inputs = {"in"}, .outputs = {"out"}};
    }
    EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Index /*max_samples*/) override
    {
        return std::vector<SignalInfo>{inputs.front()};
    }
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept override
    {
        const std::uint64_t call = calls.fetch_add(1, std::memory_order_relaxed) + 1;
        if (call >= busy_from && call <= busy_to) {
            spin_for(busy);
        }
        if (call == hang_at) {
            hanging.store(true, std::memory_order_release);
            const auto until = std::chrono::steady_clock::now() + hang_limit;
            while (!released.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < until) {
                std::this_thread::sleep_for(100us);
            }
        }
        outputs.front().data() = factor * inputs.front().data();
        return {};
    }
    void reset() noexcept override
    {
    }
    double factor = 2.0;
    std::uint64_t busy_from = 0;
    std::uint64_t busy_to = 0;
    std::chrono::nanoseconds busy{0};
    std::uint64_t hang_at = 0;
    std::chrono::nanoseconds hang_limit = 10s;
    std::atomic<std::uint64_t> calls{0};
    std::atomic<bool> hanging{false};
    std::atomic<bool> released{false};
};

/** Sums two inputs. */
class SumNode : public Node
{
public:
    NodeSpec spec() const override
    {
        return {.type = "test_sum", .inputs = {"a", "b"}, .outputs = {"out"}};
    }
    EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Index /*max_samples*/) override
    {
        return std::vector<SignalInfo>{inputs.front()};
    }
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept override
    {
        outputs.front().data() = inputs[0].data() + inputs[1].data();
        return {};
    }
    void reset() noexcept override
    {
    }
};

/** Counts, per call of process() or process_partition(), whether the calling thread flushed denormals. */
class DenormalProbe : public Node
{
public:
    explicit DenormalProbe(Index partitionUnits = 1)
    : units(partitionUnits)
    {
    }
    NodeSpec spec() const override
    {
        return {.type = "test_denormal_probe", .inputs = {"in"}, .outputs = {}};
    }
    EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> /*inputs*/, Index /*max_samples*/) override
    {
        return std::vector<SignalInfo>{};
    }
    BlockResult process(std::span<const BlockView> /*inputs*/, std::span<const BlockWriteView> /*outputs*/) noexcept override
    {
        note();
        return {};
    }
    Index partition_units() const noexcept override
    {
        return units;
    }
    BlockResult process_partition(std::span<const BlockView> /*inputs*/, std::span<const BlockWriteView> /*outputs*/, Index /*first*/,
                                  Index /*end*/) noexcept override
    {
        note();
        return {};
    }
    void reset() noexcept override
    {
    }
    void note() noexcept
    {
        (denormals_flushed() ? flushed : kept).fetch_add(1, std::memory_order_relaxed);
    }
    Index units = 1;
    std::atomic<std::uint64_t> flushed{0};
    std::atomic<std::uint64_t> kept{0};
};

/** How the acceptance graph runs: no pool, or a pool of some workers with lanes and teams. */
struct Mode
{
    const char* name = "";
    std::size_t workers = 0; /**< 0: no pool. */
    std::size_t lanes = 0;
    std::size_t team = 0;
};

std::vector<ExecutionEventKind> kinds_of(const std::vector<ExecutionEvent>& events, std::uint32_t node)
{
    std::vector<ExecutionEventKind> kinds;
    for (const ExecutionEvent& event : events) {
        if (event.node == node) {
            kinds.push_back(event.kind);
        }
    }
    return kinds;
}

/** A policy with a degradation level, an overload action and a decimation. */
NodePolicy degradable(int level, OverloadAction overload = OverloadAction::Skip, std::uint32_t decimation = 2)
{
    NodePolicy policy;
    policy.degradation_level = level;
    policy.overload = overload;
    policy.decimation = decimation;
    return policy;
}

/** A policy of an essential node. */
NodePolicy essential_node()
{
    NodePolicy policy;
    policy.essential = true;
    return policy;
}

/** A policy with a watchdog budget or hang timeout, its action and whether the node is isolated. */
NodePolicy watched_node(std::chrono::nanoseconds budget, OverrunAction overrun, std::chrono::nanoseconds hang_timeout = {}, bool isolated = false,
                        bool essential = false)
{
    NodePolicy policy;
    policy.budget = budget;
    policy.overrun_limit = 3;
    policy.overrun = overrun;
    policy.hang_timeout = hang_timeout;
    policy.isolated = isolated;
    policy.essential = essential;
    return policy;
}

std::uint32_t index_in(const CompiledGraph& graph, const std::string& id)
{
    return static_cast<std::uint32_t>(std::distance(graph.order().begin(), std::ranges::find(graph.order(), id)));
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestEngineScheduling
 *
 * @brief Teams, lanes, several sources, degradation order and watchdog of the engine's executor.
 */
class TestEngineScheduling
{
public:
    void initTestCase();
    void acceptance_parallelIsBitIdentical();
    void acceptance_parallelProcessAllocatesNothing();
    void filterPartitionsEqualTheWholeBlock();
    void lanesAndTeamsFollowTheOptions();
    void acceptance_twoSourcesAlignNominally();
    void acceptance_twoSourcesAlignByClock();
    void sourcesRejectWhatTheyCannotAlign();
    void acceptance_degradationShedsLowestLevelFirst();
    void degradationKeepsSourcesAndEssentialNodes();
    void acceptance_watchdogBypassesAndStops();
    void acceptance_watchdogReportsHangWithoutBlocking();
    void watchdogStopsHangingNodeInTheChain();
    void policiesReadAndWriteJSON();
    void denormalsFlushedOnEveryThread();

private:
    /** The acceptance graph: the recording through four band-pass filters into four averages. */
    NodeGraph bands(std::vector<std::shared_ptr<EvokedStream>>& averages) const;

    /** Runs the acceptance graph in @p mode; returns the averages and the time spent in process(). */
    std::vector<std::shared_ptr<EvokedStream>> run_bands(const Mode& mode, double& seconds, std::uint64_t* allocations = nullptr) const;

    std::string m_path;
    MatrixXd m_data; /**< The recording in memory, so timing sees no file reads. */
    std::shared_ptr<const Info> m_info;
    std::vector<int> m_codes;
    int m_trigger = -1;
};

//=============================================================================================================

void TestEngineScheduling::initTestCase()
{
    install_malloc_hook();
    m_path = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
    auto raw = read_raw_fif(m_path);
    MNE_VERIFY2(raw, "the sample data is missing");
    MatrixXd data;
    MatrixXd times;
    MNE_VERIFY(raw->read_raw_segment(data, times));
    m_trigger = trigger_row(raw->info);
    MNE_VERIFY(m_trigger >= 0);
    m_codes = event_codes(data, m_trigger);
    MNE_VERIFY(m_codes.size() >= 2);
    m_data = std::move(data);
    m_info = std::make_shared<const Info>(raw->info);
}

//=============================================================================================================

NodeGraph TestEngineScheduling::bands(std::vector<std::shared_ptr<EvokedStream>>& averages) const
{
    constexpr std::array<std::pair<double, double>, 4> kBands{{{1.0, 4.0}, {4.0, 8.0}, {8.0, 13.0}, {13.0, 30.0}}};
    NodeGraph graph;
    graph.add("source", std::make_shared<RecordingSource>(m_data, m_info));
    averages.clear();
    for (std::size_t b = 0; b < kBands.size(); ++b) {
        const std::string filter = "filter" + std::to_string(b);
        const std::string average = "average" + std::to_string(b);
        averages.push_back(std::make_shared<EvokedStream>(EvokedStream::Settings{.pre_stim = 60,
                                                                                 .post_stim = 180,
                                                                                 .trigger_channel = m_trigger,
                                                                                 .averages = 30,
                                                                                 .baseline = std::pair(-0.1f, 0.0f),
                                                                                 .event_codes = m_codes}));
        graph.add(filter, std::make_shared<FilterStream>(FilterStream::Settings{.type = IIRFilter::BandPass, .order = 4, .l_freq = kBands[b].first, .h_freq = kBands[b].second}));
        graph.add(average, averages.back());
        graph.connect("source", filter).connect(filter, average);
    }
    return graph;
}

//=============================================================================================================

std::vector<std::shared_ptr<EvokedStream>> TestEngineScheduling::run_bands(const Mode& mode, double& seconds, std::uint64_t* allocations) const
{
    std::vector<std::shared_ptr<EvokedStream>> averages;
    CompileOptions options;
    options.block_size = 100;
    if (mode.workers > 0) {
        options.pool = std::make_shared<ThreadPool>(mode.workers);
        options.lanes = mode.lanes;
        options.team_size = mode.team;
    }
    auto compiled = CompiledGraph::compile(bands(averages), options);
    if (!compiled) {
        mne::Log::warning("{}", compiled.error().message);
        return {};
    }
    CompiledGraph& graph = **compiled;
    seconds = 0.0;
    std::uint64_t counted = 0;
    bool first = true;
    while (graph.acquire(0ns)) { // reading the file allocates; it is not the real-time path
        const auto start = std::chrono::steady_clock::now();
        std::optional<AllocationScope> scope;
        if (allocations && !first) {
            scope.emplace();
        }
        const BlockResult done = graph.process();
        if (scope) {
            counted += scope->stop();
        }
        seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        first = false;
        if (!done) {
            mne::Log::warning("block failed: {}", std::string(to_string(done.error())));
            return {};
        }
    }
    if (allocations) {
        *allocations = counted;
    }
    return averages;
}

//=============================================================================================================

void TestEngineScheduling::acceptance_parallelIsBitIdentical()
{
    // Each mode runs three times; its fastest run is compared with the fastest sequential one
    const auto fastest = [this](const Mode& mode, std::vector<std::shared_ptr<EvokedStream>>& averages) {
        double best = 1e9;
        for (int repeat = 0; repeat < 3; ++repeat) {
            double seconds = 0.0;
            averages = run_bands(mode, seconds);
            best = std::min(best, seconds);
        }
        return best;
    };
    std::vector<std::shared_ptr<EvokedStream>> reference;
    const double sequentialSeconds = fastest({"sequential", 0, 0, 0}, reference);
    MNE_COMPARE(reference.size(), std::size_t{4});
    const std::array<Mode, 5> modes{{{"teams and lanes, 1 worker", 1, 0, 0},
                                     {"teams and lanes, 3 workers", 3, 0, 0},
                                     {"lanes only, 3 workers", 3, 0, 1},
                                     {"teams only, 3 workers", 3, 1, 0},
                                     {"teams of 7, 2 lanes, 5 workers", 5, 2, 7}}};
    for (const Mode& mode : modes) {
        std::vector<std::shared_ptr<EvokedStream>> averages;
        const double seconds = fastest(mode, averages);
        MNE_VERIFY2(averages.size() == reference.size(), mode.name);
        for (std::size_t b = 0; b < averages.size(); ++b) {
            MNE_VERIFY2(bit_identical(averages[b]->evoked(), reference[b]->evoked()), std::format("{}, band {}", mode.name, b));
        }
        mne::Log::info("{:32} process {:.1f} ms, sequential {:.1f} ms: speed-up {:.2f}", mode.name, 1000.0 * seconds, 1000.0 * sequentialSeconds, sequentialSeconds / seconds);
    }
}

//=============================================================================================================

void TestEngineScheduling::acceptance_parallelProcessAllocatesNothing()
{
    if (!kMallocCounted) {
        mne::Log::info("malloc is not counted on this platform or under a sanitizer; counting operator new only");
    }
    {
        AllocationScope scope;
        std::thread([] { static_cast<void>(std::make_unique<MatrixXd>(MatrixXd::Zero(10, 10))); }).join();
        MNE_VERIFY(scope.stop() > 0); // the counter sees other threads
    }
    double seconds = 0.0;
    std::uint64_t allocations = 1;
    const auto averages = run_bands({"teams and lanes", 3, 0, 0}, seconds, &allocations);
    MNE_COMPARE(averages.size(), std::size_t{4});
    MNE_COMPARE(allocations, std::uint64_t{0});
}

//=============================================================================================================

void TestEngineScheduling::filterPartitionsEqualTheWholeBlock()
{
    MatrixXd data(5, 64);
    for (Index t = 0; t < 64; ++t) {
        for (Index c = 0; c < 5; ++c) {
            data(c, t) = std::sin(0.07 * static_cast<double>((c + 1) * t)) + 0.1 * static_cast<double>(c);
        }
    }
    const std::array<SignalInfo, 1> signal{{{5, 250.0, nullptr}}};
    FilterStream::Settings settings;
    settings.picks = {4, 0, 2};
    FilterStream whole(settings);
    FilterStream split(settings);
    MNE_VERIFY(whole.prepare(signal, 64));
    MNE_VERIFY(split.prepare(signal, 64));
    MNE_COMPARE(split.partition_units(), Index{5});
    MatrixXd a(5, 64);
    MatrixXd b(5, 64);
    const std::array<BlockView, 1> in{BlockView(data.data(), 5, 64, 0, 250.0)};
    const std::array<BlockWriteView, 1> outA{BlockWriteView(a.data(), 5, 64, 0, 250.0)};
    const std::array<BlockWriteView, 1> outB{BlockWriteView(b.data(), 5, 64, 0, 250.0)};
    for (int block = 0; block < 3; ++block) {
        MNE_VERIFY(whole.process(in, outA));
        MNE_VERIFY(split.process_partition(in, outB, 3, 5));
        MNE_VERIFY(split.process_partition(in, outB, 0, 1));
        MNE_VERIFY(split.process_partition(in, outB, 1, 3));
        MNE_VERIFY(same_bits(a, b));
    }
    MNE_COMPARE(split.process_partition(in, outB, 3, 2).error(), EngineErrorCode::ShapeMismatch);
    MNE_COMPARE(split.process_partition(in, outB, 0, 6).error(), EngineErrorCode::ShapeMismatch);
    WorkNode plain;
    MNE_COMPARE(plain.partition_units(), Index{0});
    MNE_COMPARE(plain.process_partition(in, outB, 0, 1).error(), EngineErrorCode::NotPrepared);
}

//=============================================================================================================

void TestEngineScheduling::lanesAndTeamsFollowTheOptions()
{
    std::vector<std::shared_ptr<EvokedStream>> averages;
    const auto compile = [&](std::shared_ptr<ThreadPool> pool, std::size_t lanes, std::size_t team) {
        CompileOptions options;
        options.pool = std::move(pool);
        options.lanes = lanes;
        options.team_size = team;
        return CompiledGraph::compile(bands(averages), options);
    };
    auto sequential = compile(nullptr, 0, 0);
    MNE_VERIFY(sequential);
    MNE_COMPARE((*sequential)->lanes(), std::size_t{1});
    MNE_COMPARE((*sequential)->team("filter0"), std::size_t{1});

    auto pool = std::make_shared<ThreadPool>(3);
    auto parallel = compile(pool, 0, 0);
    MNE_VERIFY(parallel);
    MNE_COMPARE((*parallel)->lanes(), std::size_t{4}); // four filters side by side, four threads
    MNE_COMPARE((*parallel)->team("filter0"), std::size_t{4});
    MNE_COMPARE((*parallel)->team("average0"), std::size_t{1}); // not partitioned
    MNE_COMPARE((*parallel)->team("nobody"), std::size_t{1});
    auto narrow = compile(pool, 2, 1);
    MNE_VERIFY(narrow);
    MNE_COMPARE((*narrow)->lanes(), std::size_t{2});
    MNE_COMPARE((*narrow)->team("filter0"), std::size_t{1});
    auto wide = compile(pool, 64, 512);
    MNE_VERIFY(wide);
    MNE_COMPARE((*wide)->lanes(), std::size_t{4}); // no more than the graph has side by side
    MNE_COMPARE((*wide)->team("filter0"), static_cast<std::size_t>((*wide)->signal("source").channels));

    // A chain has nothing side by side: it runs in order, its partitioned node on a team
    NodeGraph chain;
    FilterStream::Settings band;
    band.h_freq = 10.0;
    chain.add("s", ramp(100, 100.0, 8)).add("f", std::make_shared<FilterStream>(band));
    chain.add("p", std::make_shared<Probe>()).connect("s", "f").connect("f", "p");
    CompileOptions options;
    options.block_size = 10;
    options.pool = pool;
    auto compiled = CompiledGraph::compile(chain, options);
    MNE_VERIFY(compiled);
    MNE_COMPARE((*compiled)->lanes(), std::size_t{1});
    MNE_COMPARE((*compiled)->team("f"), std::size_t{4});
    MNE_VERIFY(BlockExecutor(*compiled).run());
    MNE_COMPARE((*compiled)->node_stats("f").calls, std::uint64_t{10});
}

//=============================================================================================================

void TestEngineScheduling::acceptance_twoSourcesAlignNominally()
{
    // 1000 Hz and 250 Hz: four reference samples per sample of the other
    {
        auto eeg = ramp(1000, 1000.0, 2);
        auto slow = ramp(300, 250.0, 1);
        auto eegProbe = std::make_shared<Probe>();
        auto slowProbe = std::make_shared<Probe>();
        NodeGraph graph;
        graph.add("eeg", eeg).add("slow", slow).add("eeg_probe", eegProbe).add("slow_probe", slowProbe);
        graph.connect("eeg", "eeg_probe").connect("slow", "slow_probe");
        CompileOptions options;
        options.block_size = 40;
        auto compiled = CompiledGraph::compile(graph, options);
        MNE_VERIFY2(compiled, compiled ? "" : compiled.error().message.c_str());
        MNE_COMPARE((*compiled)->source_ids(), (StringList{"eeg", "slow"}));
        MNE_VERIFY(&(*compiled)->source() == eeg.get());
        const auto stats = BlockExecutor(*compiled).run();
        MNE_VERIFY(stats);
        MNE_COMPARE(stats->samples, std::uint64_t{1000});
        MNE_COMPARE(eegProbe->count, std::size_t{25});
        MNE_COMPARE(slowProbe->count, std::size_t{25});
        for (std::size_t k = 0; k < 25; ++k) {
            MNE_COMPARE(slowProbe->firsts[k] * 4, eegProbe->firsts[k]);
            MNE_COMPARE(slowProbe->sizes[k], Index{10});
            MNE_COMPARE(slowProbe->values[k], static_cast<double>(slowProbe->firsts[k])); // the samples of that span
        }
        const SourceStats slowStats = (*compiled)->source_stats("slow");
        MNE_COMPARE(slowStats.samples, std::uint64_t{250}); // the rest lies after the reference's end
        MNE_VERIFY(!slowStats.exact);
        MNE_COMPARE((*compiled)->output("slow").samples(), Index{10});
        MNE_COMPARE((*compiled)->output("slow").first_sample(), std::uint64_t{240});
        MNE_COMPARE((*compiled)->source_stats("eeg").samples, std::uint64_t{1000});
        MNE_COMPARE((*compiled)->source_stats("nobody").samples, std::uint64_t{0});
    }

    // 1000 Hz and 300 Hz with blocks of 7: the spans have 2 or 3 samples, adjacent, none lost or repeated
    {
        auto slowProbe = std::make_shared<Probe>();
        NodeGraph graph;
        graph.add("eeg", ramp(700, 1000.0)).add("slow", ramp(1000, 300.0)).add("slow_probe", slowProbe).connect("slow", "slow_probe");
        CompileOptions options;
        options.block_size = 7;
        auto compiled = CompiledGraph::compile(graph, options);
        MNE_VERIFY(compiled);
        MNE_VERIFY(BlockExecutor(*compiled).run());
        MNE_COMPARE(slowProbe->count, std::size_t{100});
        std::uint64_t next = 0;
        for (std::size_t k = 0; k < slowProbe->count; ++k) {
            const auto first = static_cast<std::uint64_t>(std::ceil(0.3 * static_cast<double>(7 * k) - 1e-9));
            const auto end = static_cast<std::uint64_t>(std::ceil(0.3 * static_cast<double>(7 * (k + 1)) - 1e-9));
            MNE_COMPARE(slowProbe->firsts[k], first);
            MNE_COMPARE(slowProbe->firsts[k], next);
            MNE_COMPARE(static_cast<std::uint64_t>(slowProbe->sizes[k]), end - first);
            next = end;
        }
        MNE_COMPARE(next, std::uint64_t{210});
    }

    // A slower reference: the faster source delivers several samples per reference sample
    {
        auto fastProbe = std::make_shared<Probe>();
        NodeGraph graph;
        graph.add("slow", ramp(50, 100.0)).add("fast", ramp(1000, 1000.0)).add("p", fastProbe).connect("fast", "p");
        CompileOptions options;
        options.block_size = 10;
        auto compiled = CompiledGraph::compile(graph, options);
        MNE_VERIFY(compiled);
        MNE_VERIFY(BlockExecutor(*compiled).run());
        MNE_COMPARE(fastProbe->count, std::size_t{5});
        MNE_COMPARE(fastProbe->sizes[4], Index{100});
        MNE_COMPARE((*compiled)->source_stats("fast").samples, std::uint64_t{500});
    }
}

//=============================================================================================================

void TestEngineScheduling::acceptance_twoSourcesAlignByClock()
{
    // One clock domain of 1 MHz: the reference at 1000 Hz, the other at 250 Hz from 12 ms on (its sample 0 is the
    // reference's sample 12), then from -8 ms on (its samples 0 and 1 come before the reference's sample 0)
    const std::uint64_t domain = clock_domain_id("test:shared-clock");
    for (const std::int64_t origin : {std::int64_t{12000}, std::int64_t{-8000}}) {
        auto eeg = ramp(1000, 1000.0);
        auto other = ramp(400, 250.0);
        auto probe = std::make_shared<Probe>();
        auto eegProbe = std::make_shared<Probe>();
        NodeGraph graph;
        graph.add("eeg", eeg).add("other", other).add("p", probe).add("e", eegProbe).connect("other", "p").connect("eeg", "e");
        graph.set_clock("eeg", {.domain = domain, .ticks_per_second = 1000000, .ticks_per_sample = 1000, .origin_tick = 0, .phase_locked = true});
        graph.set_clock("other", {.domain = domain, .ticks_per_second = 1000000, .ticks_per_sample = 4000, .origin_tick = origin, .phase_locked = true});
        MNE_VERIFY(graph.clock("eeg"));
        MNE_VERIFY(!graph.clock("p"));
        CompileOptions options;
        options.block_size = 40;
        auto compiled = CompiledGraph::compile(graph, options);
        MNE_VERIFY(compiled);
        MNE_VERIFY(BlockExecutor(*compiled).run());
        const SourceStats stats = (*compiled)->source_stats("other");
        MNE_VERIFY(stats.exact);
        // Every delivered sample s of the other stream lies at the instant of reference sample origin/1000 + 4 s
        const std::int64_t offset = origin / 1000;
        std::uint64_t next = origin < 0 ? 2 : 0;
        MNE_COMPARE(stats.discarded, origin < 0 ? std::uint64_t{2} : std::uint64_t{0});
        for (std::size_t k = 0; k < probe->count; ++k) {
            MNE_COMPARE(probe->firsts[k], next);
            next += static_cast<std::uint64_t>(probe->sizes[k]);
        }
        // The last span ends at the first sample at or after the reference's end (1000 ms)
        MNE_COMPARE(static_cast<std::int64_t>(next), (1000 - offset + 3) / 4);
        MNE_VERIFY(probe->count > 0);
        const std::size_t last = probe->count - 1;
        const auto firstInstant = static_cast<std::int64_t>(probe->firsts[last]) * 4 + offset; // in reference samples
        MNE_VERIFY(firstInstant >= static_cast<std::int64_t>(eegProbe->firsts.at(eegProbe->count - 1)));
        // With a later start the first reference blocks have no samples of the other stream
        if (origin > 0) {
            MNE_COMPARE(stats.empty, std::uint64_t{0}); // 12 ms lie within the first block of 40 ms
        }
    }
}

//=============================================================================================================

void TestEngineScheduling::sourcesRejectWhatTheyCannotAlign()
{
    const auto code = [](const NodeGraph& graph, const CompileOptions& options = {}) {
        auto compiled = CompiledGraph::compile(graph, options);
        return compiled ? std::optional<EngineErrorCode>() : std::optional(compiled.error().code);
    };
    NodeGraph mixed;
    mixed.add("a", ramp(100, 100.0)).add("b", ramp(100, 100.0)).add("sum", std::make_shared<SumNode>());
    mixed.connect("a", "out", "sum", "a").connect("b", "out", "sum", "b");
    MNE_COMPARE(code(mixed), EngineErrorCode::InvalidGraph);

    auto shared = ramp(100, 100.0);
    NodeGraph twice;
    twice.add("a", shared).add("b", shared);
    MNE_COMPARE(code(twice), EngineErrorCode::InvalidGraph);

    NodeGraph two;
    two.add("a", ramp(100, 100.0)).add("b", ramp(100, 50.0));
    CompileOptions unknown;
    unknown.reference = "c";
    MNE_COMPARE(code(two, unknown), EngineErrorCode::InvalidGraph);
    CompileOptions second;
    second.reference = "b";
    second.block_size = 10;
    auto byB = CompiledGraph::compile(two, second);
    MNE_VERIFY(byB);
    MNE_COMPARE((*byB)->source_ids(), (StringList{"b", "a"}));
    MNE_COMPARE((*byB)->source_stats("a").exact, false);

    BlockExecutor executor(*byB);
    MNE_VERIFY(executor.run());
    MNE_COMPARE((*byB)->source_stats("a").samples, std::uint64_t{100}); // b spans 200 samples of a, which has 100
    MNE_COMPARE((*byB)->source_stats("a").blocks, std::uint64_t{5});
    MNE_COMPARE((*byB)->source_stats("a").empty, std::uint64_t{5});

    // Another reference would prepare the sources for other block lengths: refused while byB runs
    CompileOptions first;
    first.block_size = 10;
    first.running = byB->get();
    MNE_COMPARE(code(two, first), EngineErrorCode::InvalidGraph);

    // A swap keeps every source and the reference
    first.running = nullptr;
    auto byA = CompiledGraph::compile(two, first);
    MNE_VERIFY(byA);
    MNE_COMPARE(executor.swap(*byA).error().code, EngineErrorCode::InvalidGraph);
    NodeGraph fewer;
    fewer.add("b", two.node("b"));
    auto onlyB = CompiledGraph::compile(fewer, first);
    MNE_VERIFY(onlyB);
    MNE_COMPARE(executor.swap(*onlyB).error().code, EngineErrorCode::InvalidGraph);
    MNE_VERIFY(!(*onlyB)->same_sources(**byB));
    MNE_VERIFY((*byB)->same_sources(**byB));
}

//=============================================================================================================

void TestEngineScheduling::acceptance_degradationShedsLowestLevelFirst()
{
    // An essential node is overloaded in blocks 10 to 39; level 1 goes first, then level 2, which decimates the
    // node and the one that reads from it; once the load is gone, the levels come back in reverse order
    auto load = std::make_shared<WorkNode>();
    load->busy_from = 11;
    load->busy_to = 40;
    load->busy = 3ms;
    auto levelOne = std::make_shared<WorkNode>();
    auto levelTwo = std::make_shared<WorkNode>();
    auto follower = std::make_shared<WorkNode>();
    auto output = std::make_shared<Probe>();
    NodeGraph graph;
    graph.add("s", ramp(4000, 1000.0)).add("load", load).add("one", levelOne).add("two", levelTwo).add("follower", follower).add("output", output);
    graph.connect("s", "load").connect("s", "one").connect("s", "two").connect("two", "follower").connect("load", "output");
    graph.set_policy("load", essential_node()).set_policy("output", essential_node());
    graph.set_policy("one", degradable(1)).set_policy("two", degradable(2, OverloadAction::Decimate, 2));
    CompileOptions options;
    options.block_size = 10;
    auto compiled = CompiledGraph::compile(graph, options);
    MNE_VERIFY(compiled);
    MNE_COMPARE((*compiled)->degradation_steps(), 2);
    MNE_COMPARE((*compiled)->policy("two").decimation, std::uint32_t{2});
    BlockExecutor executor(*compiled);
    RunOptions run;
    run.block_budget = 1ms;
    run.overload_blocks = 3;
    run.recovery_blocks = 5;
    const auto stats = executor.run(run);
    MNE_VERIFY(stats);
    MNE_COMPARE(stats->blocks, std::uint64_t{400});
    MNE_VERIFY(stats->overloads >= 30);
    MNE_COMPARE(stats->degradations, std::uint64_t{2});
    MNE_COMPARE(stats->recoveries, std::uint64_t{2});
    MNE_COMPARE(stats->degradation, 0);
    MNE_COMPARE((*compiled)->degradation(), 0);

    const std::vector<ExecutionEvent> events = executor.take_events();
    std::vector<std::pair<ExecutionEventKind, std::int64_t>> steps;
    for (const ExecutionEvent& event : events) {
        if (event.node == ExecutionEvent::kGraph) {
            steps.emplace_back(event.kind, event.value);
        }
    }
    const std::vector<std::pair<ExecutionEventKind, std::int64_t>> expected{
        {ExecutionEventKind::Degraded, 1}, {ExecutionEventKind::Degraded, 2}, {ExecutionEventKind::Recovered, 1}, {ExecutionEventKind::Recovered, 0}};
    MNE_COMPARE(steps, expected);
    MNE_VERIFY(events.front().block >= 12); // three overloaded blocks first

    // Level 1 was skipped longer than level 2, which was only decimated, together with the node that reads from it
    const NodeStats one = (*compiled)->node_stats("one");
    const NodeStats two = (*compiled)->node_stats("two");
    MNE_VERIFY(one.skipped >= 30);
    MNE_VERIFY(two.skipped > 0 && two.skipped < one.skipped);
    MNE_COMPARE(one.calls + one.skipped, std::uint64_t{400});
    MNE_COMPARE(two.calls + two.skipped, std::uint64_t{400});
    MNE_COMPARE((*compiled)->node_stats("follower").calls, two.calls);
    MNE_COMPARE((*compiled)->node_stats("follower").skipped, two.skipped);
    MNE_COMPARE(one.state, NodeState::Active);
    // Never the source or the essential nodes
    for (const char* id : {"s", "load", "output"}) {
        MNE_COMPARE((*compiled)->node_stats(id).skipped, std::uint64_t{0});
        MNE_COMPARE((*compiled)->node_stats(id).calls, std::uint64_t{400});
    }
    MNE_COMPARE(output->count, std::size_t{400});

    // Degrading by hand: every step, then no further; the states say who is degraded
    MNE_COMPARE((*compiled)->degrade(), 1);
    MNE_COMPARE((*compiled)->node_stats("one").state, NodeState::Degraded);
    MNE_COMPARE((*compiled)->node_stats("two").state, NodeState::Active);
    MNE_COMPARE((*compiled)->degrade(), 2);
    MNE_COMPARE((*compiled)->degrade(), 2);
    MNE_COMPARE((*compiled)->node_stats("follower").state, NodeState::Degraded);
    MNE_COMPARE((*compiled)->node_stats("load").state, NodeState::Active);
    MNE_COMPARE((*compiled)->recover(), 1);
    MNE_COMPARE((*compiled)->recover(), 0);
    MNE_COMPARE((*compiled)->recover(), 0);
    MNE_COMPARE(to_string(NodeState::Degraded), std::string_view("Degraded"));
}

//=============================================================================================================

void TestEngineScheduling::degradationKeepsSourcesAndEssentialNodes()
{
    const auto code = [](const NodeGraph& graph) {
        auto compiled = CompiledGraph::compile(graph);
        return compiled ? std::optional<EngineErrorCode>() : std::optional(compiled.error().code);
    };
    NodeGraph source;
    source.add("s", ramp(10, 100.0)).set_policy("s", degradable(1));
    MNE_COMPARE(code(source), EngineErrorCode::InvalidGraph);
    NodeGraph isolatedSource;
    isolatedSource.add("s", ramp(10, 100.0)).set_policy("s", watched_node({}, OverrunAction::Report, {}, true));
    MNE_COMPARE(code(isolatedSource), EngineErrorCode::InvalidGraph);

    // An essential node must not read from a node that may be degraded
    NodeGraph essential;
    essential.add("s", ramp(10, 100.0)).add("w", std::make_shared<WorkNode>()).add("out", std::make_shared<Probe>());
    essential.connect("s", "w").connect("w", "out");
    essential.set_policy("w", degradable(1)).set_policy("out", essential_node());
    auto refused = CompiledGraph::compile(essential);
    MNE_VERIFY(!refused);
    MNE_VERIFY(refused.error().message.find("'out'") != std::string::npos);
    essential.set_policy("out", NodePolicy());
    MNE_VERIFY(!code(essential));
    MNE_COMPARE(essential.policy("w").degradation_level, 1);
    MNE_COMPARE(essential.policy("nobody").degradation_level, 0);

    // An isolated node runs on its own: nothing may read from it
    NodeGraph isolated;
    isolated.add("s", ramp(10, 100.0)).add("w", std::make_shared<WorkNode>()).add("out", std::make_shared<Probe>());
    isolated.connect("s", "w").connect("w", "out").set_policy("w", watched_node({}, OverrunAction::Report, {}, true));
    MNE_COMPARE(code(isolated), EngineErrorCode::InvalidGraph);
}

//=============================================================================================================

void TestEngineScheduling::acceptance_watchdogBypassesAndStops()
{
    for (const OverrunAction action : {OverrunAction::Bypass, OverrunAction::Stop, OverrunAction::Report}) {
        for (const bool essential : {false, true}) {
            // The node doubles its input; from its sixth call on it takes 2 ms against a budget of 300 us
            auto slow = std::make_shared<WorkNode>();
            slow->busy_from = 6;
            slow->busy_to = 1000;
            slow->busy = 2ms;
            auto after = std::make_shared<Probe>();
            auto sibling = std::make_shared<Probe>();
            NodeGraph graph;
            graph.add("s", ramp(300, 1000.0)).add("slow", slow).add("after", after).add("sibling", sibling);
            graph.connect("s", "slow").connect("slow", "after").connect("s", "sibling");
            graph.set_policy("slow", watched_node(300us, action, {}, false, essential));
            CompileOptions options;
            options.block_size = 10;
            auto compiled = CompiledGraph::compile(graph, options);
            MNE_VERIFY(compiled);
            BlockExecutor executor(*compiled);
            MNE_VERIFY(executor.run());
            const NodeStats stats = (*compiled)->node_stats("slow");
            const std::vector<ExecutionEvent> events = executor.take_events();
            const std::vector<ExecutionEventKind> kinds = kinds_of(events, index_in(**compiled, "slow"));
            MNE_COMPARE(sibling->count, std::size_t{30});
            MNE_COMPARE(after->count, std::size_t{30});
            MNE_VERIFY(stats.longest >= 2ms);
            if (essential || action == OverrunAction::Report) {
                // Reported once per run of overruns; the node keeps running
                MNE_COMPARE(stats.calls, std::uint64_t{30});
                MNE_COMPARE(stats.overruns, std::uint64_t{25});
                MNE_COMPARE(stats.state, NodeState::Active);
                MNE_COMPARE(kinds, std::vector<ExecutionEventKind>{ExecutionEventKind::Overrun});
                MNE_COMPARE(after->values[29], 2.0 * 290.0);
                continue;
            }
            MNE_COMPARE(stats.calls, std::uint64_t{8});
            MNE_COMPARE(stats.overruns, std::uint64_t{3});
            const bool bypass = action == OverrunAction::Bypass;
            MNE_COMPARE(stats.state, bypass ? NodeState::Bypassed : NodeState::Stopped);
            MNE_COMPARE(kinds, (std::vector<ExecutionEventKind>{ExecutionEventKind::Overrun, bypass ? ExecutionEventKind::Bypassed : ExecutionEventKind::Stopped}));
            MNE_COMPARE(after->values[7], bypass ? 2.0 * 70.0 : 0.0); // the block that stopped it is not passed on
            MNE_COMPARE(after->values[8], bypass ? 80.0 : 0.0);
            MNE_COMPARE(after->values[29], bypass ? 290.0 : 0.0);
            MNE_COMPARE(to_string(stats.state), bypass ? std::string_view("Bypassed") : std::string_view("Stopped"));
        }
    }
}

//=============================================================================================================

void TestEngineScheduling::acceptance_watchdogReportsHangWithoutBlocking()
{
    // An isolated node hangs at its third block; the graph goes on without it, the watchdog reports and stops it
    auto hanging = std::make_shared<WorkNode>();
    hanging->hang_at = 3;
    auto worker = std::make_shared<WorkNode>();
    worker->busy_from = 1;
    worker->busy_to = 100000;
    worker->busy = 200us;
    auto probe = std::make_shared<Probe>();
    NodeGraph graph;
    graph.add("s", ramp(4000, 1000.0)).add("hanging", hanging).add("worker", worker).add("probe", probe);
    graph.connect("s", "hanging").connect("s", "worker").connect("worker", "probe");
    graph.set_policy("hanging", watched_node({}, OverrunAction::Stop, 20ms, true));
    CompileOptions options;
    options.block_size = 10;
    auto compiled = CompiledGraph::compile(graph, options);
    MNE_VERIFY(compiled);
    MNE_VERIFY((*compiled)->watched());
    std::vector<ExecutionEvent> events;
    {
        BlockExecutor executor(*compiled);
        const auto start = std::chrono::steady_clock::now();
        const auto stats = executor.run();
        const auto took = std::chrono::steady_clock::now() - start;
        MNE_VERIFY(stats);
        MNE_COMPARE(stats->blocks, std::uint64_t{400});
        MNE_VERIFY(took < 5s); // the hanging node waits for 10 s unless released
        events = executor.take_events();
    }
    MNE_VERIFY(hanging->hanging.load());
    MNE_COMPARE(hanging->calls.load(), std::uint64_t{3});
    MNE_COMPARE(probe->count, std::size_t{400});
    const NodeStats stats = (*compiled)->node_stats("hanging");
    MNE_COMPARE(stats.state, NodeState::Stopped);
    MNE_VERIFY(stats.dropped > 0);
    // Dropped blocks (once per run of them; under load also before the hang), then the hang and the stop
    const std::vector<ExecutionEventKind> kinds = kinds_of(events, index_in(**compiled, "hanging"));
    const auto hangAt = std::ranges::find(kinds, ExecutionEventKind::Hang);
    MNE_VERIFY(hangAt != kinds.end() && hangAt + 1 != kinds.end() && *(hangAt + 1) == ExecutionEventKind::Stopped);
    MNE_VERIFY(std::ranges::count(kinds, ExecutionEventKind::Dropped) >= 1);
    MNE_COMPARE(std::ranges::count(kinds, ExecutionEventKind::Dropped) + 2, std::ssize(kinds));
    const auto hang = std::ranges::find(events, ExecutionEventKind::Hang, &ExecutionEvent::kind);
    MNE_VERIFY(hang->value >= std::chrono::nanoseconds(20ms).count());
    MNE_COMPARE(to_string(ExecutionEventKind::Hang), std::string_view("Hang"));
    // The event log of an application names every kind as it is declared (MNE Scan's alert "event"); a value of no
    // kind, as read from a log of a later version, is "Unknown"
    constexpr std::array<std::string_view, 16> kNames = {"Overrun", "Bypassed", "Stopped", "Hang", "Dropped", "Degraded",
                                                         "Recovered", "IncidentFault", "IncidentDeadline", "IncidentConfidence", "IncidentLimit",
                                                         "ReactionTaken", "Resumed", "Clamped", "HoldDeclared", "ParameterCommitted"};
    for (std::size_t k = 0; k < kNames.size(); ++k) {
        MNE_COMPARE(to_string(static_cast<ExecutionEventKind>(k)), kNames[k]);
    }
    MNE_COMPARE(to_string(static_cast<ExecutionEventKind>(kNames.size())), std::string_view("Unknown"));
    MNE_COMPARE((*compiled)->lost_events(), std::uint64_t{0});
    hanging->released = true;
    compiled->reset(); // its thread returns and ends with the graph
}

//=============================================================================================================

void TestEngineScheduling::watchdogStopsHangingNodeInTheChain()
{
    // A node in the chain that hangs for 150 ms: the block waits for it, the watchdog reports it while it hangs, and
    // once it returns it no longer runs; the node that reads from it sees zeros
    auto hanging = std::make_shared<WorkNode>();
    hanging->hang_at = 3;
    hanging->hang_limit = 150ms;
    auto after = std::make_shared<Probe>();
    NodeGraph graph;
    graph.add("s", ramp(100, 1000.0)).add("hanging", hanging).add("after", after).connect("s", "hanging").connect("hanging", "after");
    graph.set_policy("hanging", watched_node({}, OverrunAction::Stop, 20ms));
    CompileOptions options;
    options.block_size = 10;
    auto compiled = CompiledGraph::compile(graph, options);
    MNE_VERIFY(compiled);
    BlockExecutor executor(*compiled);
    MNE_VERIFY(executor.run());
    MNE_COMPARE(hanging->calls.load(), std::uint64_t{3});
    MNE_COMPARE((*compiled)->node_stats("hanging").state, NodeState::Stopped);
    MNE_COMPARE(after->count, std::size_t{10});
    MNE_COMPARE(after->values[1], 2.0 * 10.0);
    MNE_COMPARE(after->values[2], 0.0); // stopped while it hung: its block is not passed on
    MNE_COMPARE(after->values[9], 0.0);
    const auto kinds = kinds_of(executor.take_events(), index_in(**compiled, "hanging"));
    MNE_COMPARE(kinds, (std::vector<ExecutionEventKind>{ExecutionEventKind::Hang, ExecutionEventKind::Stopped}));

    // check_hangs() reports a call once, and nothing between calls
    MNE_COMPARE((*compiled)->check_hangs(std::chrono::steady_clock::now() + 1h), std::size_t{0});
}

//=============================================================================================================

void TestEngineScheduling::policiesReadAndWriteJSON()
{
    const NodePolicy policy{.degradation_level = 2,
                            .essential = false,
                            .overload = OverloadAction::Decimate,
                            .decimation = 4,
                            .budget = 250us,
                            .overrun_limit = 5,
                            .overrun = OverrunAction::Bypass,
                            .hang_timeout = 50ms,
                            .isolated = true};
    const JSONObject json = node_policy_to_json(policy);
    MNE_COMPARE(json["overload"].to_std_string(), std::string("decimate"));
    MNE_COMPARE(json["budget_us"].to_double(), 250.0);
    auto back = node_policy_from_json(json);
    MNE_VERIFY(back);
    MNE_VERIFY(*back == policy);
    MNE_VERIFY(node_policy_to_json(NodePolicy{}).empty());
    const NodePolicy stop = watched_node({}, OverrunAction::Stop, {}, false, true);
    MNE_VERIFY(*node_policy_from_json(node_policy_to_json(stop)) == stop);
    MNE_COMPARE(node_policy_from_json(JSONObject{{"overload", "drop"}}).error().code, EngineErrorCode::InvalidParameter);
    MNE_COMPARE(node_policy_from_json(JSONObject{{"overrun", "panic"}}).error().code, EngineErrorCode::InvalidParameter);
    MNE_COMPARE(node_policy_from_json(JSONObject{{"decimation", 0}}).error().code, EngineErrorCode::InvalidParameter);
    MNE_COMPARE(node_policy_from_json(JSONObject{{"degradation_level", -1}}).error().code, EngineErrorCode::InvalidParameter);
    MNE_COMPARE(node_policy_from_json(JSONObject{{"budget_us", -3.0}}).error().code, EngineErrorCode::InvalidParameter);
    MNE_COMPARE(node_policy_from_json(JSONObject{{"hang_timeout_us", "soon"}}).error().code, EngineErrorCode::InvalidParameter);
}

//=============================================================================================================

void TestEngineScheduling::denormalsFlushedOnEveryThread()
{
    if (!flush_denormals(true) && !denormals_flushed()) {
        MNE_SKIP("this platform has no flush-to-zero mode");
    }
    flush_denormals(false);

    // A team (partitions on the pool's workers), two lanes side by side and an isolated sink on a thread of its own
    for (const bool flush : {true, false}) {
        auto team = std::make_shared<DenormalProbe>(8);
        auto lane = std::make_shared<DenormalProbe>();
        auto isolated = std::make_shared<DenormalProbe>();
        NodeGraph graph;
        graph.add("s", ramp(2000, 1000.0, 8)).add("team", team).add("lane", lane).add("isolated", isolated);
        graph.connect("s", "team").connect("s", "lane").connect("s", "isolated");
        graph.set_policy("isolated", watched_node(0ns, OverrunAction::Report, 0ns, true));
        CompileOptions options;
        options.block_size = 10;
        options.pool = std::make_shared<ThreadPool>(3);
        auto compiled = CompiledGraph::compile(graph, options);
        MNE_VERIFY(compiled);
        MNE_VERIFY((*compiled)->lanes() > 1);
        MNE_VERIFY((*compiled)->team("team") > 1);
        RunOptions run;
        run.flush_denormals = flush;
        MNE_VERIFY(BlockExecutor(*compiled).run(run));
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (isolated->flushed + isolated->kept == 0 && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(1ms);
        }
        for (const auto& [name, probe] : {std::pair{"team", team}, std::pair{"lane", lane}, std::pair{"isolated", isolated}}) {
            const std::uint64_t right = flush ? probe->flushed.load() : probe->kept.load();
            const std::uint64_t wrong = flush ? probe->kept.load() : probe->flushed.load();
            MNE_VERIFY2(right > 0 && wrong == 0, name);
        }
        MNE_VERIFY(!denormals_flushed());
    }
}

//=============================================================================================================

MNE_TEST_MAIN(TestEngineScheduling, MNE_TEST(acceptance_parallelIsBitIdentical), MNE_TEST(acceptance_parallelProcessAllocatesNothing), MNE_TEST(filterPartitionsEqualTheWholeBlock), MNE_TEST(lanesAndTeamsFollowTheOptions), MNE_TEST(acceptance_twoSourcesAlignNominally), MNE_TEST(acceptance_twoSourcesAlignByClock), MNE_TEST(sourcesRejectWhatTheyCannotAlign), MNE_TEST(acceptance_degradationShedsLowestLevelFirst), MNE_TEST(degradationKeepsSourcesAndEssentialNodes), MNE_TEST(acceptance_watchdogBypassesAndStops), MNE_TEST(acceptance_watchdogReportsHangWithoutBlocking), MNE_TEST(watchdogStopsHangingNodeInTheChain), MNE_TEST(policiesReadAndWriteJSON), MNE_TEST(denormalsFlushedOnEveryThread))
