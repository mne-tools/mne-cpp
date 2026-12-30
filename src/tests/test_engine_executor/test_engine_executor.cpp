//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_engine_executor.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests of the engine's compiled graphs and block executor: the acceptance of T14.4a.
 *
 * A replay -> filter -> average graph runs offline (a recording read as fast as possible, and a fiff:// replay
 * without pacing) and in real time (a paced fiff:// replay) with the same nodes, and gives bit-identical evoked
 * responses; a graph swapped in during a real-time run loses no sample; process() of the nodes allocates nothing,
 * counted with a malloc hook (macOS, glibc) and a replaced operator new (everywhere).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/core/constants.h>
#include <mne/core/info.h>
#include <mne/dsp/filter/iir_design.h>
#include <mne/dsp/filter/iir_filter.h>
#include <mne/base/thread_pool.h>
#include <mne/engine/block_executor.h>
#include <mne/engine/compiled_graph.h>
#include <mne/engine/node.h>
#include <mne/engine/nodes/covariance_stream.h>
#include <mne/engine/nodes/evoked_stream.h>
#include <mne/engine/nodes/filter_stream.h>
#include <mne/engine/nodes/noise_psd_stream.h>
#include <mne/engine/nodes/recording_source.h>
#include <mne/engine/nodes/source_estimate_stream.h>
#include <mne/engine/nodes/stream_source.h>
#include <mne/fwd/forward.h>
#include <mne/io/fiff/fiff_raw_io.h>
#if defined(__APPLE__)
#include <malloc/malloc.h>
#endif
#include <mne/base/string_utils.h>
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
#include <bit>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <stop_token>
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

// Counts heap allocations of one thread while it is switched on. Every platform counts operator new; macOS and
// glibc also count malloc, calloc and realloc, which is what Eigen allocates with. Sanitizers bring their own
// allocator, so under them only operator new is counted.

#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer) || __has_feature(realtime_sanitizer)
#define MNE_TEST_SANITIZED 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define MNE_TEST_SANITIZED 1
#endif

namespace
{

std::atomic<bool> g_counting{false};
std::atomic<std::thread::id> g_countedThread{};
std::atomic<std::uint64_t> g_allocations{0};

void note_allocation() noexcept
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

/** The number of onsets per event code on @p row, as EvokedStream finds them. */
std::map<int, int> event_counts(const MatrixXd& data, int row)
{
    std::map<int, int> counts;
    for (Index t = 1; t < data.cols(); ++t) {
        if (data(row, t - 1) < 0.5 && data(row, t) >= 0.5) {
            ++counts[static_cast<int>(std::lround(data(row, t)))];
        }
    }
    return counts;
}

/** The acceptance graph: source -> causal band-pass -> averaging per event code. */
NodeGraph replay_filter_average(std::shared_ptr<SourceNode> source, std::shared_ptr<FilterStream> filter, std::shared_ptr<EvokedStream> average)
{
    NodeGraph graph;
    graph.add("source", std::move(source)).add("filter", std::move(filter)).add("average", std::move(average));
    graph.connect("source", "filter").connect("filter", "average");
    return graph;
}

std::shared_ptr<FilterStream> band_pass()
{
    return std::make_shared<FilterStream>(FilterStream::Settings{.type = IIRFilter::BandPass, .order = 4, .l_freq = 1.0, .h_freq = 40.0});
}

/**
 * Averages every epoch of @p codes: @p averages is the most onsets of one code. The node keeps that many epochs per
 * code allocated, so a larger number only costs memory (376 channels x 240 samples are 0.7 MB per epoch).
 */
std::shared_ptr<EvokedStream> averaging(int trigger, std::vector<int> codes, int averages)
{
    return std::make_shared<EvokedStream>(EvokedStream::Settings{.pre_stim = 60,
                                                                 .post_stim = 180,
                                                                 .trigger_channel = trigger,
                                                                 .averages = averages,
                                                                 .baseline = std::pair(-0.1f, 0.0f),
                                                                 .event_codes = std::move(codes)});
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
        mne::Log::warning("{} vs {} evoked responses", a.evoked.size(), b.evoked.size());
        return false;
    }
    for (std::size_t i = 0; i < a.evoked.size(); ++i) {
        const Evoked& x = a.evoked[i];
        const Evoked& y = b.evoked[i];
        if (x.comment != y.comment || x.nave != y.nave || x.data.rows() != y.data.rows() || x.data.cols() != y.data.cols() ||
            !same_bits(x.data, y.data)) {
            mne::Log::warning("evoked {} differs (nave {} vs {})", x.comment, x.nave, y.nave);
            return false;
        }
    }
    return true;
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

/** A sink that records the first sample of every block in preallocated memory. */
class BlockProbe : public Node
{
public:
    NodeSpec spec() const override
    {
        return {.type = "test_probe", .inputs = {"in"}, .outputs = {}};
    }
    EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> /*inputs*/, Index /*max_samples*/) override
    {
        firsts.assign(100000, 0);
        sizes.assign(100000, 0);
        count = 0;
        return std::vector<SignalInfo>{};
    }
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept override
    {
        if (count < firsts.size()) {
            firsts[count] = inputs.front().first_sample();
            sizes[count] = inputs.front().samples();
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
    std::size_t count = 0;
};

/** A node that fails every other block and passes its input on otherwise. */
class FlakyNode : public Node
{
public:
    NodeSpec spec() const override
    {
        return {.type = "test_flaky", .inputs = {"in"}, .outputs = {"out"}};
    }
    EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Index /*max_samples*/) override
    {
        if (failPrepare) {
            return engine_error(EngineErrorCode::InvalidParameter, "refused");
        }
        return std::vector<SignalInfo>{inputs.front()};
    }
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept override
    {
        if (++calls % 2 == 0) {
            return std::unexpected(EngineErrorCode::Failed);
        }
        outputs.front().data() = inputs.front().data();
        return {};
    }
    void reset() noexcept override
    {
    }
    int calls = 0;
    bool failPrepare = false;
};

/** A source that never has a block (Timeout) or fails (Source), as asked. */
class SilentSource : public SourceNode
{
public:
    explicit SilentSource(EngineErrorCode answer)
    : m_answer(answer)
    {
    }
    NodeSpec spec() const override
    {
        return {.type = "test_silent", .inputs = {}, .outputs = {"out"}};
    }
    EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> /*inputs*/, Index /*max_samples*/) override
    {
        return std::vector<SignalInfo>{{1, 100.0, nullptr, {}}};
    }
    BlockResult acquire(std::chrono::nanoseconds timeout) noexcept override
    {
        std::this_thread::sleep_for(std::min<std::chrono::nanoseconds>(timeout, 1ms));
        return std::unexpected(m_answer);
    }
    BlockResult process(std::span<const BlockView> /*inputs*/, std::span<const BlockWriteView> /*outputs*/) noexcept override
    {
        return {};
    }
    void reset() noexcept override
    {
    }
    Index acquired_samples() const noexcept override
    {
        return 0;
    }
    std::uint64_t acquired_first_sample() const noexcept override
    {
        return 0;
    }

private:
    EngineErrorCode m_answer;
};

/** A node whose prepare() returns @p outputs signals of @p channels channels for its one output port. */
class Misprepared : public Node
{
public:
    Misprepared(std::size_t outputs, Index channels)
    : m_outputs(outputs)
    , m_channels(channels)
    {
    }
    NodeSpec spec() const override
    {
        return {.type = "test_misprepared", .inputs = {"in"}, .outputs = {"out"}};
    }
    EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> /*inputs*/, Index /*max_samples*/) override
    {
        return std::vector<SignalInfo>(m_outputs, SignalInfo{m_channels, 1.0, nullptr, {}});
    }
    BlockResult process(std::span<const BlockView> /*inputs*/, std::span<const BlockWriteView> /*outputs*/) noexcept override
    {
        return {};
    }
    void reset() noexcept override
    {
    }

private:
    std::size_t m_outputs;
    Index m_channels;
};

/** A node with two outputs and no inputs that is not a source. */
class Orphan : public Node
{
public:
    NodeSpec spec() const override
    {
        return {.type = "test_orphan", .inputs = {}, .outputs = {"a", "b"}};
    }
    EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> /*inputs*/, Index /*max_samples*/) override
    {
        return std::vector<SignalInfo>{{1, 1.0, nullptr, {}}, {1, 1.0, nullptr, {}}};
    }
    BlockResult process(std::span<const BlockView> /*inputs*/, std::span<const BlockWriteView> /*outputs*/) noexcept override
    {
        return {};
    }
    void reset() noexcept override
    {
    }
};

std::shared_ptr<RecordingSource> ramp(Index samples, Index channels = 2)
{
    MatrixXd data(channels, samples);
    for (Index t = 0; t < samples; ++t) {
        for (Index c = 0; c < channels; ++c) {
            data(c, t) = static_cast<double>(t) + 1000.0 * static_cast<double>(c);
        }
    }
    return std::make_shared<RecordingSource>(std::move(data), nullptr, 100.0);
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestEngineExecutor
 *
 * @brief Compiled graphs, the block executor and its swap, the acceptance graph offline and in real time.
 */
class TestEngineExecutor
{
public:
    void initTestCase();
    void compileRejectsBrokenGraphs();
    void processCountsAndZeroesFailedBlocks();
    void executorRunsStopsAndLimits();
    void swapNeedsTheSameSource();
    void executorReportsTimeoutsAndFailures();
    void compileChecksWhatNodesPrepare();
    void filterEqualsWholeRecording();
    void filterChecksItsSettings();
    void evokedNodeEqualsUpdate();
    void covarianceNodeEqualsUpdate();
    void spectrumNode();
    void acceptance_offlineAndRealTimeAreBitIdentical();
    void acceptance_swapDuringRealTimeLosesNoSample();
    void acceptance_processAllocatesNothing();
    void sourceEstimateNodeAllocatesNothing();
    void sourceEstimateNodeEstimatesOnlyWhatIsRead();
    void acceptance_parallelGraphUnderLoadIsBitIdentical();

private:
    std::string m_path;
    std::shared_ptr<const Info> m_info;
    std::vector<int> m_codes;
    int m_averages = 1; /**< The most onsets of one event code: every epoch is averaged. */
    int m_trigger = -1;
    std::uint64_t m_samples = 0;             /**< Samples of the recording. */
    std::shared_ptr<EvokedStream> m_offline; /**< The offline result of the acceptance graph. */
};

//=============================================================================================================

void TestEngineExecutor::initTestCase()
{
    install_malloc_hook();
    m_path = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
    auto raw = read_raw_fif(m_path);
    MNE_VERIFY2(raw, "the sample data is missing");
    MatrixXd data;
    MatrixXd times;
    MNE_VERIFY(raw->read_raw_segment(data, times));
    m_info = std::make_shared<const Info>(raw->info);
    m_trigger = trigger_row(*m_info);
    MNE_VERIFY(m_trigger >= 0);
    for (const auto& [code, count] : event_counts(data, m_trigger)) {
        m_codes.push_back(code);
        m_averages = std::max(m_averages, count);
    }
    m_samples = static_cast<std::uint64_t>(data.cols());
    MNE_VERIFY(m_codes.size() >= 2);
}

//=============================================================================================================

void TestEngineExecutor::compileRejectsBrokenGraphs()
{
    const auto code = [](const NodeGraph& graph, const CompileOptions& options = {}) {
        auto compiled = CompiledGraph::compile(graph, options);
        return compiled ? std::optional<EngineErrorCode>() : std::optional(compiled.error().code);
    };
    NodeGraph good;
    good.add("source", ramp(10)).add("probe", std::make_shared<BlockProbe>()).connect("source", "probe");
    MNE_VERIFY(!code(good));
    MNE_COMPARE(code(good, {.block_size = 0}), EngineErrorCode::InvalidParameter);

    NodeGraph noSource;
    noSource.add("probe", std::make_shared<BlockProbe>());
    MNE_COMPARE(code(noSource), EngineErrorCode::InvalidGraph); // its input is not connected
    NodeGraph empty;
    MNE_COMPARE(code(empty), EngineErrorCode::InvalidGraph);
    NodeGraph twoSources; // since T14.4b a graph has several sources, aligned to the first one
    twoSources.add("a", ramp(10)).add("b", ramp(10));
    MNE_VERIFY(!code(twoSources));
    NodeGraph orphan;
    orphan.add("o", std::make_shared<Orphan>());
    MNE_COMPARE(code(orphan), EngineErrorCode::InvalidGraph);
    NodeGraph twice;
    twice.add("s", ramp(10)).add("s", ramp(10));
    MNE_COMPARE(code(twice), EngineErrorCode::InvalidGraph);
    NodeGraph null;
    null.add("s", nullptr);
    MNE_COMPARE(code(null), EngineErrorCode::InvalidGraph);
    NodeGraph unknownNode;
    unknownNode.add("s", ramp(10)).add("p", std::make_shared<BlockProbe>()).connect("s", "nowhere").connect("s", "p");
    MNE_COMPARE(code(unknownNode), EngineErrorCode::InvalidGraph);
    NodeGraph unknownPort;
    unknownPort.add("s", ramp(10)).add("p", std::make_shared<BlockProbe>()).connect("s", "out", "p", "nope");
    MNE_COMPARE(code(unknownPort), EngineErrorCode::InvalidGraph);
    NodeGraph connectedTwice;
    connectedTwice.add("s", ramp(10)).add("p", std::make_shared<BlockProbe>()).connect("s", "p").connect("s", "p");
    MNE_COMPARE(code(connectedTwice), EngineErrorCode::InvalidGraph);
    NodeGraph cycle;
    cycle.add("s", ramp(10)).add("a", std::make_shared<FlakyNode>()).add("b", std::make_shared<FlakyNode>());
    cycle.connect("a", "b").connect("b", "a");
    MNE_COMPARE(code(cycle), EngineErrorCode::InvalidGraph);

    // A node that refuses its inputs names itself
    auto refusing = std::make_shared<FlakyNode>();
    refusing->failPrepare = true;
    NodeGraph refused;
    refused.add("s", ramp(10)).add("refusing", refusing).connect("s", "refusing");
    auto compiled = CompiledGraph::compile(refused);
    MNE_VERIFY(!compiled);
    MNE_COMPARE(compiled.error().code, EngineErrorCode::InvalidParameter);
    MNE_VERIFY(compiled.error().message.find("refusing") != std::string::npos);
    MNE_COMPARE(to_string(EngineErrorCode::InvalidParameter), std::string_view("InvalidParameter"));
}

//=============================================================================================================

void TestEngineExecutor::processCountsAndZeroesFailedBlocks()
{
    auto flaky = std::make_shared<FlakyNode>();
    auto probe = std::make_shared<BlockProbe>();
    NodeGraph graph;
    graph.add("s", ramp(25)).add("flaky", flaky).add("probe", probe).connect("s", "flaky").connect("flaky", "probe");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 10});
    MNE_VERIFY(compiled);
    CompiledGraph& g = **compiled;
    MNE_COMPARE(g.order(), (StringList{"s", "flaky", "probe"}));
    MNE_VERIFY(g.allocation_free());
    MNE_COMPARE(g.block_size(), Index{10});
    MNE_COMPARE(g.signal("s").channels, Index{2});
    MNE_COMPARE(g.signal("probe").channels, Index{0}); // no output port
    MNE_VERIFY(g.output("s").samples() == 0);          // no block yet
    MNE_VERIFY(!g.node("nobody"));
    MNE_VERIFY(g.attributes("s").empty());
    MNE_VERIFY(g.type("s").empty());

    MNE_VERIFY(g.acquire(0ns));
    MNE_VERIFY(g.process());
    MNE_COMPARE(g.output("flaky").data()(1, 3), 1003.0);
    MNE_VERIFY(g.acquire(0ns));
    MNE_COMPARE(g.process().error(), EngineErrorCode::Failed);
    MNE_VERIFY(g.output("flaky").data().isZero());
    MNE_COMPARE(g.errors("flaky"), std::uint64_t{1});
    MNE_COMPARE(g.errors("probe"), std::uint64_t{0});
    MNE_VERIFY(g.acquire(0ns));
    MNE_VERIFY(g.process());
    MNE_COMPARE(g.output("s").samples(), Index{5}); // the rest
    MNE_COMPARE(g.output("s").first_sample(), std::uint64_t{20});
    MNE_COMPARE(g.acquire(0ns).error(), EngineErrorCode::EndOfStream);
    MNE_COMPARE(g.blocks(), std::uint64_t{3});
    MNE_COMPARE(probe->count, std::size_t{3});

    // A source rewinds; a node prepared for the same inputs is not prepared again in another graph
    g.source().reset();
    MNE_VERIFY(g.acquire(0ns));
    MNE_COMPARE(g.source().acquired_first_sample(), std::uint64_t{0});
    auto again = CompiledGraph::compile(graph, {.block_size = 10});
    MNE_VERIFY(again);
    MNE_COMPARE(probe->count, std::size_t{3});
    auto resized = CompiledGraph::compile(graph, {.block_size = 5});
    MNE_VERIFY(resized);
    MNE_COMPARE(probe->count, std::size_t{0});
}

//=============================================================================================================

void TestEngineExecutor::executorRunsStopsAndLimits()
{
    auto probe = std::make_shared<BlockProbe>();
    NodeGraph graph;
    graph.add("s", ramp(1000)).add("probe", probe).connect("s", "probe");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 10});
    MNE_VERIFY(compiled);
    BlockExecutor executor(*compiled);
    MNE_COMPARE(executor.graph(), *compiled);
    MNE_VERIFY(!executor.running());

    // An immediate stop can precede worker startup. It consumes no samples and does not cancel the next run.
    std::stop_source cancelled;
    cancelled.request_stop();
    const auto beforeStart = executor.run({.max_blocks = 1}, cancelled.get_token());
    MNE_VERIFY(beforeStart);
    MNE_COMPARE(beforeStart->blocks, std::uint64_t{0});
    MNE_COMPARE(beforeStart->samples, std::uint64_t{0});
    MNE_VERIFY(!executor.running());

    auto first = executor.run({.max_blocks = 30});
    MNE_VERIFY(first);
    MNE_COMPARE(first->blocks, std::uint64_t{30});
    MNE_COMPARE(first->next_sample, std::uint64_t{300});
    auto rest = executor.run();
    MNE_VERIFY(rest);
    MNE_COMPARE(rest->samples, std::uint64_t{1000});
    MNE_COMPARE(rest->gaps, std::uint64_t{0});
    MNE_COMPARE(rest->errors, std::uint64_t{0});
    MNE_COMPARE(executor.stats().blocks, std::uint64_t{100});

    // stop() from another thread ends a run that waits
    (*compiled)->source().reset();
    executor.stop();
    MNE_VERIFY(executor.run({.max_blocks = 1}));
    std::atomic<bool> done{false};
    std::thread stopper([&executor, &done] {
        while (!executor.running() && !done.load()) {
            std::this_thread::yield();
        }
        executor.stop();
    });
    auto stopped = executor.run();
    done = true;
    stopper.join();
    MNE_VERIFY(stopped);
    MNE_VERIFY(stopped->blocks <= 200);
}

//=============================================================================================================

void TestEngineExecutor::swapNeedsTheSameSource()
{
    auto source = ramp(100);
    NodeGraph graph;
    graph.add("s", source).add("probe", std::make_shared<BlockProbe>()).connect("s", "probe");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 10});
    MNE_VERIFY(compiled);
    BlockExecutor executor(*compiled);

    NodeGraph other;
    other.add("s", ramp(100)).add("probe", std::make_shared<BlockProbe>()).connect("s", "probe");
    auto foreign = CompiledGraph::compile(other, {.block_size = 10});
    MNE_COMPARE(executor.swap(*foreign).error().code, EngineErrorCode::InvalidGraph);
    auto longer = CompiledGraph::compile(graph, {.block_size = 20});
    MNE_COMPARE(executor.swap(*longer).error().code, EngineErrorCode::InvalidGraph);
    MNE_COMPARE(executor.swap(nullptr).error().code, EngineErrorCode::InvalidGraph);

    // Without a run the swap takes effect at once
    NodeGraph next;
    next.add("s", source).add("probe", std::make_shared<BlockProbe>()).connect("s", "probe");
    auto swapped = CompiledGraph::compile(next, {.block_size = 10});
    MNE_VERIFY(executor.swap(*swapped));
    MNE_COMPARE(executor.graph(), *swapped);
    MNE_COMPARE(executor.stats().swaps, std::uint64_t{1});
    MNE_VERIFY(executor.run());
    MNE_COMPARE((*swapped)->blocks(), std::uint64_t{10});
}

//=============================================================================================================

void TestEngineExecutor::executorReportsTimeoutsAndFailures()
{
    // A source that fails ends the run with its error
    NodeGraph failing;
    failing.add("s", std::make_shared<SilentSource>(EngineErrorCode::Source));
    auto failed = BlockExecutor(*CompiledGraph::compile(failing)).run();
    MNE_VERIFY(!failed);
    MNE_COMPARE(failed.error().code, EngineErrorCode::Source);

    // A source without blocks counts timeouts until stop(); a second run at the same time is refused, and swaps
    // queue up behind each other until the running thread takes them
    auto silent = std::make_shared<SilentSource>(EngineErrorCode::Timeout);
    NodeGraph quiet;
    quiet.add("s", silent);
    BlockExecutor executor(*CompiledGraph::compile(quiet));
    EngineExpected<RunStats> stats;
    std::thread runner([&] { stats = executor.run({.timeout = 1ms}); });
    while (!executor.running()) {
        std::this_thread::yield();
    }
    MNE_COMPARE(executor.run().error().code, EngineErrorCode::InvalidGraph);
    auto first = CompiledGraph::compile(quiet);
    auto second = CompiledGraph::compile(quiet);
    MNE_VERIFY(executor.swap(*first));
    MNE_VERIFY(executor.swap(*second)); // waits until the first one was taken
    while (executor.stats().swaps < 2) {
        std::this_thread::sleep_for(1ms);
    }
    executor.stop();
    runner.join();
    MNE_VERIFY(stats);
    MNE_VERIFY(stats->timeouts > 0);
    MNE_COMPARE(stats->blocks, std::uint64_t{0});
    MNE_COMPARE(executor.graph(), *second);
}

//=============================================================================================================

void TestEngineExecutor::compileChecksWhatNodesPrepare()
{
    const auto code = [](std::size_t outputs, Index channels) {
        NodeGraph graph;
        graph.add("s", ramp(10)).add("m", std::make_shared<Misprepared>(outputs, channels)).connect("s", "m");
        auto compiled = CompiledGraph::compile(graph);
        return compiled ? std::optional<EngineErrorCode>() : std::optional(compiled.error().code);
    };
    MNE_VERIFY(!code(1, 3));
    MNE_COMPARE(code(2, 3), EngineErrorCode::Failed);  // two signals for one port
    MNE_COMPARE(code(1, -1), EngineErrorCode::Failed); // a negative channel count
}

//=============================================================================================================

void TestEngineExecutor::filterEqualsWholeRecording()
{
    // Causal filtering does not depend on the blocks: it equals the sections run over the whole recording
    const Index samples = 997;
    MatrixXd data(3, samples);
    for (Index t = 0; t < samples; ++t) {
        data(0, t) = std::sin(0.05 * static_cast<double>(t)) + 0.3 * std::sin(1.9 * static_cast<double>(t));
        data(1, t) = t % 37 == 0 ? 1.0 : 0.0;
        data(2, t) = 1e-12 * std::cos(0.4 * static_cast<double>(t));
    }
    auto info = std::make_shared<Info>();
    info->sfreq = 250.0;
    for (const char* name : {"EEG 001", "STI 014", "MEG 0111"}) {
        ChannelInfo ch;
        ch.ch_name = name;
        ch.kind = name[0] == 'S' ? FIFFV_STIM_CH : (name[0] == 'E' ? FIFFV_EEG_CH : FIFFV_MEG_CH);
        info->chs.push_back(ch);
        info->ch_names.emplace_back(name);
    }
    for (const Index block : {Index{1}, Index{7}, Index{64}, Index{1000}}) {
        auto filter = band_pass();
        auto probe = std::make_shared<BlockProbe>();
        NodeGraph graph;
        graph.add("s", std::make_shared<RecordingSource>(data, info)).add("filter", filter).add("probe", probe);
        graph.connect("s", "filter").connect("filter", "probe");
        auto compiled = CompiledGraph::compile(graph, {.block_size = block});
        MNE_VERIFY(compiled);
        MatrixXd filtered(3, samples);
        Index done = 0;
        while ((*compiled)->acquire(0ns)) {
            MNE_VERIFY((*compiled)->process());
            const BlockView out = (*compiled)->output("filter");
            filtered.middleCols(done, out.samples()) = out.data();
            done += out.samples();
        }
        MNE_COMPARE(done, samples);
        for (const Index row : {Index{0}, Index{2}}) {
            const RowVectorXd input = data.row(row);
            const auto whole = IIRFilter::applySos({input.data(), static_cast<std::size_t>(input.size())}, filter->sections());
            MNE_COMPARE(whole.size(), static_cast<std::size_t>(samples));
            for (Index t = 0; t < samples; ++t) {
                MNE_VERIFY2(std::bit_cast<std::uint64_t>(whole[t]) == std::bit_cast<std::uint64_t>(filtered(row, t)),
                            std::format("block {}, row {}, sample {}", block, row, t));
            }
        }
        MNE_VERIFY(filtered.row(1) == data.row(1)); // the stimulus channel passes unfiltered
    }
}

//=============================================================================================================

void TestEngineExecutor::filterChecksItsSettings()
{
    const auto prepared = [](FilterStream::Settings settings, Index channels = 2) {
        FilterStream filter(std::move(settings));
        const std::array<SignalInfo, 1> in{{{channels, 100.0, nullptr}}};
        return filter.prepare(in, 10);
    };
    MNE_VERIFY(prepared({.type = IIRFilter::LowPass, .h_freq = 20.0}));
    MNE_VERIFY(prepared({.type = IIRFilter::HighPass, .l_freq = 0.5}));
    MNE_VERIFY(prepared({.type = IIRFilter::BandStop, .l_freq = 45.0, .h_freq = 49.0}));
    MNE_COMPARE(prepared({.type = IIRFilter::LowPass, .h_freq = 60.0}).error().code, EngineErrorCode::InvalidParameter);
    MNE_COMPARE(prepared({.type = IIRFilter::BandPass, .l_freq = 30.0, .h_freq = 20.0}).error().code, EngineErrorCode::InvalidParameter);
    MNE_COMPARE(prepared({.order = 0}).error().code, EngineErrorCode::InvalidParameter);
    MNE_COMPARE(prepared({.picks = {2}}).error().code, EngineErrorCode::InvalidParameter);
    MNE_VERIFY(prepared({.picks = {1}}));

    // The other prototypes are scipy.signal.iirfilter's: the sections of an elliptic low-pass are iirfilter_zpk's
    FilterStream elliptic({.type = IIRFilter::LowPass, .h_freq = 20.0, .family = IirFamily::Elliptic, .rp = 0.5, .rs = 50.0});
    const std::array<SignalInfo, 1> twoChannels{{{2, 100.0, nullptr}}};
    MNE_VERIFY(elliptic.prepare(twoChannels, 10));
    const std::vector<IIRBiquad> expected = zpk_to_sos(*iirfilter_zpk(4, {0.4}, FilterBand::LowPass, IirFamily::Elliptic, 0.5, 50.0));
    MNE_COMPARE(elliptic.sections().size(), expected.size());
    for (std::size_t k = 0; k < expected.size(); ++k) {
        MNE_VERIFY(elliptic.sections()[k].b0 == expected[k].b0 && elliptic.sections()[k].a1 == expected[k].a1 && elliptic.sections()[k].a2 == expected[k].a2);
    }
    MNE_VERIFY(std::get<std::string>(*elliptic.parameter("family")) == "ellip");
    MNE_COMPARE(prepared({.type = IIRFilter::LowPass, .h_freq = 20.0, .family = IirFamily::ChebyshevI, .rp = 0.0}).error().code, EngineErrorCode::InvalidParameter);

    FilterStream filter({.picks = {1}});
    MNE_COMPARE(filter.spec().type, std::string("filter_stream"));
    MNE_VERIFY(filter.sections().empty());
    MatrixXd in = MatrixXd::Ones(2, 4);
    MatrixXd out(2, 4);
    const std::array<BlockView, 1> inputs{BlockView(in.data(), 2, 4, 0, 100.0)};
    const std::array<BlockWriteView, 1> outputs{BlockWriteView(out.data(), 2, 4, 0, 100.0)};
    MNE_COMPARE(filter.process(inputs, outputs).error(), EngineErrorCode::NotPrepared);
    const std::array<SignalInfo, 1> signal{{{2, 100.0, nullptr}}};
    MNE_VERIFY(filter.prepare(signal, 4));
    MNE_VERIFY(filter.process(inputs, outputs));
    MNE_VERIFY(out.row(0) == in.row(0)); // not picked
    MNE_VERIFY(out(1, 0) != 1.0);
    filter.reset();
    MNE_COMPARE(filter.process(inputs, {}).error(), EngineErrorCode::ShapeMismatch);
    MNE_COMPARE(outputs.front().view().samples(), Index{4});
}

//=============================================================================================================

void TestEngineExecutor::evokedNodeEqualsUpdate()
{
    // process() of declared codes gives what update() gives; other codes are ignored, undeclared ones dropped
    auto info = std::make_shared<Info>();
    info->sfreq = 1000.0;
    for (const char* name : {"MEG 0111", "STI 014"}) {
        ChannelInfo ch;
        ch.ch_name = name;
        ch.kind = name[0] == 'S' ? FIFFV_STIM_CH : FIFFV_MEG_CH;
        ch.unit = name[0] == 'S' ? FIFF_UNIT_NONE : FIFF_UNIT_T;
        info->chs.push_back(ch);
        info->ch_names.emplace_back(name);
    }
    MatrixXd stream = MatrixXd::Zero(2, 3000);
    stream.row(0) = RowVectorXd::LinSpaced(3000, -1.0, 2.0);
    for (int onset = 50; onset < 2900; onset += 97) {
        stream(1, onset) = onset % 3 == 0 ? 2.0 : 1.0;
        stream(0, onset + 3) += 1e-3 * onset;
    }
    const EvokedStream::Settings settings{.pre_stim = 20, .post_stim = 120, .trigger_channel = 1, .averages = 7, .baseline = std::pair(-0.02f, 0.0f)};

    EvokedStream reference(info, settings);
    for (Index start = 0; start < stream.cols(); start += 333) {
        static_cast<void>(reference.update(stream.middleCols(start, std::min<Index>(333, stream.cols() - start))));
    }

    auto declared = settings;
    declared.event_codes = {1, 2};
    auto node = std::make_shared<EvokedStream>(declared);
    MNE_COMPARE(node->spec().type, std::string("evoked_stream"));
    NodeGraph graph;
    graph.add("s", std::make_shared<RecordingSource>(stream, info)).add("average", node).connect("s", "average");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 41});
    MNE_VERIFY(compiled);
    BlockExecutor executor(*compiled);
    MNE_VERIFY(executor.run());
    MNE_VERIFY(bit_identical(node->evoked(), reference.evoked()));
    MNE_COMPARE(node->dropped(), std::uint64_t{0});

    auto onlyOne = settings;
    onlyOne.event_codes = {2};
    auto partial = std::make_shared<EvokedStream>(onlyOne);
    NodeGraph partialGraph;
    partialGraph.add("s", std::make_shared<RecordingSource>(stream, info)).add("average", partial).connect("s", "average");
    MNE_VERIFY(BlockExecutor(*CompiledGraph::compile(partialGraph, {.block_size = 64})).run());
    MNE_COMPARE(partial->evoked().evoked.size(), std::size_t{1});
    MNE_COMPARE(partial->evoked().evoked.front().comment, std::string("2"));

    auto undeclared = std::make_shared<EvokedStream>(settings);
    NodeGraph undeclaredGraph;
    undeclaredGraph.add("s", std::make_shared<RecordingSource>(stream, info)).add("average", undeclared).connect("s", "average");
    MNE_VERIFY(BlockExecutor(*CompiledGraph::compile(undeclaredGraph, {.block_size = 64})).run());
    MNE_VERIFY(undeclared->evoked().evoked.empty());
    MNE_VERIFY(undeclared->dropped() > 0);

    // Without measurement info the node cannot be prepared
    EvokedStream blind(settings);
    const std::array<SignalInfo, 1> noInfo{{{2, 1000.0, nullptr}}};
    MNE_COMPARE(blind.prepare(noInfo, 10).error().code, EngineErrorCode::ShapeMismatch);
    const std::array<SignalInfo, 1> wrong{{{3, 1000.0, info}}};
    MNE_COMPARE(blind.prepare(wrong, 10).error().code, EngineErrorCode::ShapeMismatch);
    MNE_COMPARE(blind.process({}, {}).error(), EngineErrorCode::NotPrepared);
}

//=============================================================================================================

void TestEngineExecutor::covarianceNodeEqualsUpdate()
{
    auto info = std::make_shared<Info>();
    info->sfreq = 200.0;
    for (const char* name : {"EEG 001", "EEG 002", "STI 014"}) {
        ChannelInfo ch;
        ch.ch_name = name;
        ch.kind = name[0] == 'S' ? FIFFV_STIM_CH : FIFFV_EEG_CH;
        ch.unit = name[0] == 'S' ? FIFF_UNIT_NONE : FIFF_UNIT_V;
        ch.chpos.coil_type = FIFFV_COIL_EEG;
        info->chs.push_back(ch);
        info->ch_names.emplace_back(name);
    }
    info->nchan = 3;
    MatrixXd data(3, 500);
    for (Index t = 0; t < 500; ++t) {
        data(0, t) = std::sin(0.3 * static_cast<double>(t));
        data(1, t) = std::cos(0.11 * static_cast<double>(t)) + 0.01 * static_cast<double>(t % 7);
        data(2, t) = 0.0;
    }
    CovarianceStream reference(*info, 0.5);
    for (Index start = 0; start < 500; start += 50) {
        reference.update(data.middleCols(start, 50));
    }
    auto node = std::make_shared<CovarianceStream>(0.5);
    NodeGraph graph;
    graph.add("s", std::make_shared<RecordingSource>(data, info)).add("cov", node).connect("s", "cov");
    MNE_VERIFY(BlockExecutor(*CompiledGraph::compile(graph, {.block_size = 50})).run());
    const auto a = reference.covariance();
    const auto b = node->covariance();
    MNE_VERIFY(a && b);
    MNE_VERIFY(a->data == b->data);
    MNE_COMPARE(node->spec().type, std::string("covariance_stream"));
    MNE_COMPARE(CovarianceStream(1.0).process({}, {}).error(), EngineErrorCode::NotPrepared);
}

//=============================================================================================================

void TestEngineExecutor::spectrumNode()
{
    MatrixXd data(1, 640);
    for (Index t = 0; t < 640; ++t) {
        data(0, t) = std::sin(2.0 * 3.14159265358979 * 25.0 * static_cast<double>(t) / 200.0);
    }
    NoisePSDStream reference(64, 200.0, 10);
    std::optional<MatrixXd> expected;
    for (Index start = 0; start < 640; start += 64) {
        expected = reference.estimate_spectrum(data.middleCols(start, 64));
    }
    auto node = std::make_shared<NoisePSDStream>(64, 0.0, 10);
    MNE_VERIFY(node->spec().allocation_free);
    NodeGraph graph;
    graph.add("s", std::make_shared<RecordingSource>(data, nullptr, 200.0)).add("psd", node).connect("s", "psd");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 64});
    MNE_VERIFY(compiled);
    MNE_VERIFY((*compiled)->allocation_free());
    MNE_VERIFY(BlockExecutor(*compiled).run());
    MNE_VERIFY(expected && node->spectrum());
    MNE_VERIFY(*expected == *node->spectrum());
}

//=============================================================================================================

void TestEngineExecutor::acceptance_offlineAndRealTimeAreBitIdentical()
{
    // Offline: the recording read as fast as the nodes run
    auto recording = RecordingSource::open(m_path);
    MNE_VERIFY(recording);
    m_offline = averaging(m_trigger, m_codes, m_averages);
    auto offline = CompiledGraph::compile(replay_filter_average(*recording, band_pass(), m_offline), {.block_size = 100});
    MNE_VERIFY2(offline, offline ? "" : offline.error().message.c_str());
    MNE_VERIFY((*offline)->allocation_free());
    const auto offlineStats = BlockExecutor(*offline).run();
    MNE_VERIFY(offlineStats);
    MNE_COMPARE(static_cast<Index>(offlineStats->samples), (*recording)->samples());
    MNE_VERIFY(m_offline->evoked().evoked.size() >= 2);
    for (const Evoked& evoked : m_offline->evoked().evoked) {
        MNE_VERIFY(evoked.nave > 0);
    }

    // The same graph on an unpaced fiff:// replay, and on a paced one: an acquisition stream drives the run
    for (const char* uri : {"realtime=0", "realtime=1&speed=8"}) {
        const bool paced = std::string(uri) == "realtime=1&speed=8";
        auto replay = StreamSource::open("fiff://" + m_path + "?" + uri, {.gating = !paced});
        MNE_VERIFY2(replay, replay ? "" : replay.error().message.c_str());
        auto average = averaging(m_trigger, m_codes, m_averages);
        auto live = CompiledGraph::compile(replay_filter_average(*replay, band_pass(), average), {.block_size = 100});
        MNE_VERIFY2(live, live ? "" : live.error().message.c_str());
        const auto start = std::chrono::steady_clock::now();
        const auto stats = BlockExecutor(*live).run({.timeout = 2s});
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        MNE_VERIFY(stats);
        MNE_COMPARE(stats->samples, offlineStats->samples);
        MNE_COMPARE(stats->lost, std::uint64_t{0});
        MNE_COMPARE(stats->gaps, std::uint64_t{0});
        MNE_COMPARE(stats->errors, std::uint64_t{0});
        MNE_VERIFY2(bit_identical(average->evoked(), m_offline->evoked()), uri);
        if (paced) {
            // Paced at eight times real time: it took about an eighth of the recording's duration
            const double duration = static_cast<double>(stats->samples) / m_info->sfreq / 8.0;
            MNE_VERIFY2(seconds > 0.8 * duration, std::format("{} s for {} s", seconds, duration));
        }
    }
}

//=============================================================================================================

void TestEngineExecutor::acceptance_swapDuringRealTimeLosesNoSample()
{
    MNE_VERIFY(m_offline);
    auto replay = StreamSource::open("fiff://" + m_path + "?realtime=1&speed=8");
    MNE_VERIFY(replay);
    auto filter = band_pass();
    auto average = averaging(m_trigger, m_codes, m_averages);
    auto first = CompiledGraph::compile(replay_filter_average(*replay, filter, average), {.block_size = 100});
    MNE_VERIFY(first);
    BlockExecutor executor(*first);
    EngineExpected<RunStats> result;
    std::thread runner([&] { result = executor.run({.timeout = 2s}); });

    // Two swaps during the run, each compiled off the running thread: a probe joins, then a covariance replaces it
    while (executor.stats().blocks < 10) {
        std::this_thread::sleep_for(1ms);
    }
    auto probe = std::make_shared<BlockProbe>();
    NodeGraph withProbe = replay_filter_average(*replay, filter, average);
    withProbe.add("probe", probe).connect("filter", "probe");
    auto second = CompiledGraph::compile(withProbe, {.block_size = 100, .running = first->get()});
    MNE_VERIFY(second);
    MNE_VERIFY(executor.swap(*second));
    const std::uint64_t swappedAt = executor.stats().next_sample;
    while (executor.stats().blocks < 30) {
        std::this_thread::sleep_for(1ms);
    }
    NodeGraph withCovariance = replay_filter_average(*replay, filter, average);
    auto covariance = std::make_shared<CovarianceStream>(std::numeric_limits<double>::infinity());
    withCovariance.add("cov", covariance).connect("filter", "cov");
    auto third = CompiledGraph::compile(withCovariance, {.block_size = 100, .running = second->get()});
    MNE_COMPARE(CompiledGraph::compile(withCovariance, {.block_size = 50, .running = second->get()}).error().code, EngineErrorCode::InvalidGraph);
    MNE_VERIFY(third);
    MNE_VERIFY(executor.swap(*third));
    runner.join();

    MNE_VERIFY(result);
    MNE_COMPARE(result->swaps, std::uint64_t{2});
    MNE_COMPARE(result->gaps, std::uint64_t{0});
    MNE_COMPARE(result->lost, std::uint64_t{0});
    MNE_COMPARE(result->samples, m_samples);
    MNE_COMPARE(executor.graph(), *third);

    // The probe saw a contiguous run of blocks from the swap on, until the next swap
    MNE_VERIFY(probe->count >= 10);
    MNE_VERIFY(probe->firsts[0] >= swappedAt);
    for (std::size_t i = 1; i < probe->count; ++i) {
        MNE_COMPARE(probe->firsts[i], probe->firsts[i - 1] + static_cast<std::uint64_t>(probe->sizes[i - 1]));
    }
    MNE_VERIFY(covariance->covariance());

    // The filter and the averaging ran in all three graphs and saw every sample: the result is the offline one
    MNE_VERIFY(bit_identical(average->evoked(), m_offline->evoked()));
}

//=============================================================================================================

void TestEngineExecutor::acceptance_processAllocatesNothing()
{
    if (!kMallocCounted) {
        mne::Log::info("malloc is not counted on this platform or under a sanitizer; counting operator new only");
    }
    {
        // A first allocation is seen, so the counter works
        AllocationScope scope;
        auto probe = std::make_unique<MatrixXd>(MatrixXd::Zero(10, 10));
        MNE_VERIFY(scope.stop() > 0);
    }

    // The acceptance graph on the recording, with a running covariance and noise spectrum of the filtered data
    auto recording = RecordingSource::open(m_path);
    MNE_VERIFY(recording);
    NodeGraph graph = replay_filter_average(*recording, band_pass(), averaging(m_trigger, m_codes, m_averages));
    graph.add("cov", std::make_shared<CovarianceStream>(1.0)).connect("filter", "cov");
    graph.add("psd", std::make_shared<NoisePSDStream>(256, 0.0, 10)).connect("filter", "psd");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 100});
    MNE_VERIFY(compiled);
    MNE_VERIFY((*compiled)->allocation_free());
    std::uint64_t allocations = 0;
    std::uint64_t blocks = 0;
    while ((*compiled)->acquire(0ns)) { // reading the file allocates; it is not the real-time path
        AllocationScope scope;
        const BlockResult done = (*compiled)->process();
        allocations += scope.stop();
        MNE_VERIFY(done);
        ++blocks;
    }
    MNE_VERIFY(blocks > 50);
    MNE_COMPARE(allocations, std::uint64_t{0});

    // The same nodes on a stream: acquire() and process() of the stream source allocate nothing either
    auto replay = StreamSource::open("fiff://" + m_path + "?realtime=0", {.gating = true});
    MNE_VERIFY(replay);
    auto live = CompiledGraph::compile(replay_filter_average(*replay, band_pass(), averaging(m_trigger, m_codes, m_averages)), {.block_size = 100});
    MNE_VERIFY(live);
    MNE_VERIFY((*live)->acquire(2s)); // the first acquire() starts the device
    MNE_VERIFY((*live)->process());
    allocations = 0;
    blocks = 0;
    while (true) {
        AllocationScope scope;
        const BlockResult ready = (*live)->acquire(2s);
        if (!ready) {
            scope.stop();
            MNE_COMPARE(ready.error(), EngineErrorCode::EndOfStream);
            break;
        }
        const BlockResult done = (*live)->process();
        allocations += scope.stop();
        MNE_VERIFY(done);
        ++blocks;
    }
    MNE_VERIFY(blocks > 50);
    MNE_COMPARE(allocations, std::uint64_t{0});
}

//=============================================================================================================

void TestEngineExecutor::sourceEstimateNodeAllocatesNothing()
{
    auto raw = read_raw_fif(m_path);
    MNE_VERIFY(raw);
    MatrixXd data;
    MatrixXd times;
    MNE_VERIFY(raw->read_raw_segment(data, times, raw->first_samp, raw->first_samp + 1199));
    const std::filesystem::path forward = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
    const Forward fwd = Forward(forward).pick_types(true, false);
    CovarianceStream noise(*m_info);
    noise.update(data);
    auto node = std::make_shared<SourceEstimateStream>(*m_info, fwd);
    MNE_VERIFY(node->update(*noise.covariance()));
    MNE_VERIFY(node->spec().allocation_free);
    NodeGraph graph;
    graph.add("s", std::make_shared<RecordingSource>(data, m_info)).add("inverse", node).connect("s", "inverse");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 100});
    MNE_VERIFY2(compiled, compiled ? "" : compiled.error().message.c_str());
    MNE_VERIFY((*compiled)->allocation_free());
    std::uint64_t allocations = 0;
    Index blocks = 0;
    while ((*compiled)->acquire(0ns)) {
        AllocationScope scope;
        const BlockResult done = (*compiled)->process();
        allocations += scope.stop();
        MNE_VERIFY(done);
        ++blocks;
    }
    MNE_COMPARE(blocks, Index{12});
    MNE_COMPARE(allocations, std::uint64_t{0});
}

//=============================================================================================================

void TestEngineExecutor::sourceEstimateNodeEstimatesOnlyWhatIsRead()
{
    auto raw = read_raw_fif(m_path);
    MNE_VERIFY(raw);
    MatrixXd data;
    MatrixXd times;
    MNE_VERIFY(raw->read_raw_segment(data, times, raw->first_samp, raw->first_samp + 1199));
    const std::filesystem::path forward = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
    const Forward fwd = Forward(forward).pick_types(true, false);
    CovarianceStream noise(*m_info);
    noise.update(data);
    struct Run
    {
        bool compiled = false;
        std::vector<VectorXd> published; /**< Each new "estimate". */
        double output = 0.0;             /**< Largest magnitude of the output's last block. */
        std::uint64_t allocations = 0;
    };
    // The same estimate with its output read by nobody, by the application (read_outputs) and by anyone (no read_outputs)
    const auto run = [&](std::optional<std::vector<std::pair<std::string, std::string>>> read) {
        Run result;
        auto node = std::make_shared<SourceEstimateStream>(*m_info, fwd);
        if (!node->update(*noise.covariance())) {
            return result;
        }
        NodeGraph graph;
        graph.add("s", std::make_shared<RecordingSource>(data, m_info)).add("inverse", node).connect("s", "inverse");
        CompileOptions options;
        options.block_size = 100;
        options.read_outputs = std::move(read);
        auto compiled = CompiledGraph::compile(graph, options);
        if (!compiled) {
            return result;
        }
        result.compiled = true;
        std::uint64_t version = 0;
        while ((*compiled)->acquire(0ns)) {
            AllocationScope scope;
            const BlockResult done = (*compiled)->process();
            result.allocations += scope.stop();
            SourceEstimateStream::Published values;
            if (const std::uint64_t latest = node->latest(values); done && latest != version) {
                version = latest;
                result.published.push_back(values.values);
            }
        }
        result.output = (*compiled)->output("inverse").data().cwiseAbs().maxCoeff();
        return result;
    };
    const Run nobody = run(std::vector<std::pair<std::string, std::string>>{});
    const Run application = run(std::vector<std::pair<std::string, std::string>>{{"inverse", ""}});
    const Run anyone = run(std::nullopt);
    MNE_VERIFY(nobody.compiled && application.compiled && anyone.compiled);
    // Unread, the output stays empty and only the published sample is estimated, without allocating; it equals the
    // sample of the whole block's estimate
    MNE_COMPARE(nobody.output, 0.0);
    MNE_VERIFY(application.output > 0.0 && anyone.output > 0.0);
    MNE_COMPARE(nobody.allocations, std::uint64_t{0});
    MNE_VERIFY(!anyone.published.empty());
    MNE_COMPARE(nobody.published.size(), anyone.published.size());
    MNE_COMPARE(application.published.size(), anyone.published.size());
    for (std::size_t i = 0; i < anyone.published.size(); ++i) {
        const double largest = anyone.published[i].cwiseAbs().maxCoeff();
        MNE_VERIFY(largest > 0.0);
        MNE_VERIFY2((nobody.published[i] - anyone.published[i]).cwiseAbs().maxCoeff() <= 1e-12 * largest, std::format("estimate {}", i).c_str());
        MNE_VERIFY2(application.published[i] == anyone.published[i], std::format("estimate {}", i).c_str());
    }
}

//=============================================================================================================

void TestEngineExecutor::acceptance_parallelGraphUnderLoadIsBitIdentical()
{
    // Two filter -> average branches, side by side on lanes, each filter on a team, on a machine with more busy
    // threads than cores: the pool's workers are descheduled in the middle of their partitions, and the thread
    // that runs the graph waits for them without sleeping (RealtimeSanitizer reports a sleep, a yield or any other
    // blocking call). The averages equal those of the sequential schedule bit for bit.
    const auto branches = [](const std::shared_ptr<SourceNode>& source, std::shared_ptr<EvokedStream> broad, std::shared_ptr<EvokedStream> alpha) {
        NodeGraph graph = replay_filter_average(source, band_pass(), std::move(broad));
        graph.add("alpha_filter", std::make_shared<FilterStream>(FilterStream::Settings{.type = IIRFilter::BandPass, .order = 4, .l_freq = 8.0, .h_freq = 12.0}));
        graph.add("alpha_average", std::move(alpha)).connect("source", "alpha_filter").connect("alpha_filter", "alpha_average");
        return graph;
    };
    auto recording = RecordingSource::open(m_path);
    MNE_VERIFY(recording);
    auto broad = averaging(m_trigger, m_codes, m_averages);
    auto alpha = averaging(m_trigger, m_codes, m_averages);
    auto sequential = CompiledGraph::compile(branches(*recording, broad, alpha), {.block_size = 100});
    MNE_VERIFY(sequential);
    MNE_VERIFY(BlockExecutor(*sequential).run());

    recording = RecordingSource::open(m_path);
    MNE_VERIFY(recording);
    auto broadOnPool = averaging(m_trigger, m_codes, m_averages);
    auto alphaOnPool = averaging(m_trigger, m_codes, m_averages);
    auto pool = std::make_shared<ThreadPool>(3);
    pool->set_spin_duration(std::chrono::microseconds(0)); // workers sleep between blocks and are woken for each
    CompileOptions options;
    options.block_size = 100;
    options.pool = pool;
    auto parallel = CompiledGraph::compile(branches(*recording, broadOnPool, alphaOnPool), options);
    MNE_VERIFY(parallel);
    MNE_VERIFY((*parallel)->lanes() > 1);
    MNE_VERIFY((*parallel)->team("filter") > 1);
    RunOptions run;
    run.block_budget = 1s; // a deadline for every block, which the spinning wait checks
    EngineExpected<RunStats> stats;
    {
        const ArtificialLoad load;
        stats = BlockExecutor(*parallel).run(run);
    }
    MNE_VERIFY(stats);
    MNE_COMPARE(stats->samples, m_samples);
    MNE_COMPARE(stats->errors, std::uint64_t{0});
    MNE_VERIFY(bit_identical(broadOnPool->evoked(), broad->evoked()));
    MNE_VERIFY(bit_identical(alphaOnPool->evoked(), alpha->evoked()));
}

//=============================================================================================================

MNE_TEST_MAIN(TestEngineExecutor, MNE_TEST(compileRejectsBrokenGraphs), MNE_TEST(processCountsAndZeroesFailedBlocks), MNE_TEST(executorRunsStopsAndLimits), MNE_TEST(swapNeedsTheSameSource), MNE_TEST(executorReportsTimeoutsAndFailures), MNE_TEST(compileChecksWhatNodesPrepare), MNE_TEST(filterEqualsWholeRecording), MNE_TEST(filterChecksItsSettings), MNE_TEST(evokedNodeEqualsUpdate), MNE_TEST(covarianceNodeEqualsUpdate), MNE_TEST(spectrumNode), MNE_TEST(acceptance_offlineAndRealTimeAreBitIdentical), MNE_TEST(acceptance_swapDuringRealTimeLosesNoSample), MNE_TEST(acceptance_processAllocatesNothing), MNE_TEST(sourceEstimateNodeAllocatesNothing), MNE_TEST(sourceEstimateNodeEstimatesOnlyWhatIsRead), MNE_TEST(acceptance_parallelGraphUnderLoadIsBitIdentical))
