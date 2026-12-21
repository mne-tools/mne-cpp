//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     compiled_graph.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    NodeGraph and CompiledGraph definitions.
 *
 * Lanes: process() resets, per node, the number of nodes it still waits for and lets a fixed number of lanes (one
 * parallel_for_partitions() of the thread pool) claim ready nodes with an atomic exchange, run them and release the
 * nodes that read from them. A lane leaves when no node is ready and none runs that could make one ready; the lane
 * that finishes a node always looks for the nodes it released, so no node is left behind. The pool's loop is the
 * barrier at the end of the block; its real-time form (with the block's deadline) lets the calling thread wait for
 * the workers only by spinning. Writes to a buffer happen before the release of its readers (acquire-release on
 * their counters), so every node sees complete inputs. A node that returns after the deadline of the block (the
 * budget given to process()) reports a deadline incident before it releases its readers.
 *
 * Isolated nodes run on a thread of their own with copies of their inputs, handed over through an atomic mailbox
 * (idle, posted, exit); while the thread is busy, blocks are dropped for it. Its run-time state and the event ring
 * are shared with the thread, so a node that never returns can outlive its graph.
 *
 * Timing: a node is timed on the cycle counter, whether or not the graph records its timing, because the watchdog
 * needs its time; the steady clock is read only for nodes with a hang timeout, whose start check_hangs() compares
 * with the control side's clock. With timing, each lane, each isolated node and process() itself write their records
 * into a single-producer ring of their own; a lane is run by one thread per block, and the pool's loop orders the
 * blocks, so every ring has one writer at a time.
 *
 * Live parameters: set_parameter() stages a change on the control side and posts it into a single-producer,
 * single-consumer mailbox; process() commits the due changes before the block and posts each into a second ring
 * of committed changes, which retire_parameters() empties on the control side, where the replaced state is freed.
 * At most kParameterCapacity changes are posted and not yet retired, so neither ring can overflow.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "compiled_graph.h"

#include "node_registry.h"
#include <mne/acq/stream_timebase.h>
#include <mne/base/cycle_clock.h>
#include <mne/mna/parameter_tree.h>
#include <mne/base/denormal_flush.h>
#include <mne/base/thread_pool.h>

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
#include <cmath>
#include <format>
#include <iterator>
#include <map>
#include <mutex>
#include <thread>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

const JSONObject& no_attributes()
{
    static const JSONObject empty;
    return empty;
}

/** Index of @p name in @p ports; the only port if @p name is empty; -1 if there is none. */
int port_index(const std::vector<std::string>& ports, std::string_view name)
{
    if (name.empty()) {
        return ports.size() == 1 ? 0 : -1;
    }
    const auto it = std::ranges::find(ports, name);
    return it == ports.end() ? -1 : static_cast<int>(std::distance(ports.begin(), it));
}


/**
 * For every model node and every stimulation output it reaches, one shortest path from the model to the output, found
 * breadth first; models in the order they were added, outputs in the order they are reached.
 */
std::vector<std::vector<std::size_t>> find_model_stimulation_paths(const std::vector<NodeSpec>& specs, const std::vector<std::vector<std::size_t>>& readers)
{
    const std::size_t count = specs.size();
    std::vector<std::vector<std::size_t>> paths;
    for (std::size_t model = 0; model < count; ++model) {
        if (!specs[model].model) {
            continue;
        }
        std::vector<std::size_t> parent(count, count);
        std::vector<bool> seen(count, false);
        std::vector<std::size_t> queue;
        queue.reserve(count);
        queue.push_back(model);
        seen[model] = true;
        for (std::size_t q = 0; q < queue.size(); ++q) {
            const std::size_t at = queue[q];
            if (specs[at].person_output == PersonOutput::Stimulation) {
                std::vector<std::size_t> path;
                path.reserve(count);
                for (std::size_t n = at; n != count; n = parent[n]) {
                    path.push_back(n);
                }
                std::ranges::reverse(path);
                paths.push_back(std::move(path));
            }
            for (const std::size_t reader : readers[at]) {
                if (!seen[reader]) {
                    seen[reader] = true;
                    parent[reader] = at;
                    queue.push_back(reader);
                }
            }
        }
    }
    return paths;
}

/** What an output to a person needs per block: copies of its inputs for clamps and reactions, the last values it
 * received, and the energy window of its limit. */
struct OutputState
{
    OutputSafety safety;
    std::vector<Eigen::MatrixXd> copies;   /**< Per input, allocated for the longest block: what the output receives when it is not the input. */
    std::vector<BlockWriteView> copyViews; /**< Writable views of the copies, for a SafetyHandler. */
    std::vector<Eigen::VectorXd> last;     /**< Per input, the last sample the output received. */
    std::vector<double> window;            /**< Energy of each of the last samples received, a ring as long as the energy window. */
    std::vector<double> energies;          /**< Energy of each sample of the current block. */
    std::size_t position = 0;              /**< Oldest sample of the ring. */
    double sum = 0.0;                      /**< Energy in the ring. */
    double dt = 0.0;                       /**< Sample period. */
    bool clamping = false;                 /**< The last block was clamped: a run of clamped blocks is reported once. */
};

/** The reaction of an output to an incident of a cause. */
SafetyReaction reaction_to(const OutputSafety& safety, ExecutionEventKind cause) noexcept
{
    switch (cause) {
        case ExecutionEventKind::IncidentFault:
            return safety.on_fault;
        case ExecutionEventKind::IncidentDeadline:
            return safety.on_deadline;
        case ExecutionEventKind::IncidentConfidence:
            return safety.on_confidence;
        case ExecutionEventKind::IncidentLimit:
            return safety.on_limit;
        default:
            return SafetyReaction::Silence;
    }
}

/** An incident packed into one word: the cause in the low byte, the node that caused it above; 0 for none. */
constexpr std::uint64_t pack_incident(ExecutionEventKind cause, std::size_t node) noexcept
{
    return (static_cast<std::uint64_t>(node) << 8U) | static_cast<std::uint64_t>(cause);
}

/** Tells the core that the thread spins: pause on x86, isb on AArch64 (where yield is a no-op on Apple silicon). */
inline void cpu_relax() noexcept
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

// The calls the effect analysis cannot see through on the real-time path; RealtimeSanitizer checks them at run time
MNE_NONBLOCKING_UNCHECKED_BEGIN

/** The steady clock; a read costs tens of nanoseconds (vDSO, commpage), no system call. */
std::chrono::steady_clock::time_point steady_now() noexcept MNE_NONBLOCKING
{
    return std::chrono::steady_clock::now();
}

/** The steady clock in nanoseconds. */
std::int64_t now_ns() noexcept MNE_NONBLOCKING
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(steady_now().time_since_epoch()).count();
}

/**
 * Wakes the thread of an isolated node: an atomic notify, one system call only if the thread sleeps (a futex wake
 * on Linux, issued through syscall(), which the Realtime CI job suppresses by this function's name). Not inlined
 * and without a tail call, so the name stays on the stack.
 */
#if defined(__clang__)
__attribute__((noinline, disable_tail_calls))
#elif defined(__GNUC__)
__attribute__((noinline))
#endif
void wake_isolated_node(std::atomic<std::uint32_t>& mailbox) noexcept MNE_NONBLOCKING
{
    mailbox.notify_one();
}

MNE_NONBLOCKING_UNCHECKED_END

/**
 * Runs @p body on @p partitions fixed partitions of [0, @p count) on the pool, the calling thread included: after
 * its first loop the pool allocates nothing and takes no lock (T14.3), and the calling thread waits for the other
 * threads by spinning, never sleeping; waking a sleeping worker is the one system call the standard allows.
 *
 * @return Whether every partition had returned by @p deadline.
 */
template<class Body>
bool run_partitions(ThreadPool& pool, std::size_t count, std::size_t partitions, const Body& body, std::chrono::steady_clock::time_point deadline) noexcept
    MNE_NONBLOCKING
{
    return pool.parallel_for_partitions(0, count, partitions, body, deadline);
}

/** Block result of a node in one block: 0 for success, else 1 + the error code. */
std::uint8_t result_code(const BlockResult& result) noexcept
{
    return result ? std::uint8_t{0} : static_cast<std::uint8_t>(1 + static_cast<int>(result.error()));
}

/** First sample of @p to at or after the instant of sample @p sample of the reference, at nominal rates. */
std::uint64_t nominal_sample(std::uint64_t sample, long double ratio) noexcept
{
    const long double x = static_cast<long double>(sample) * ratio;
    const long double nearest = std::round(x);
    if (std::fabs(x - nearest) <= 1e-9L * std::max(1.0L, x)) {
        return static_cast<std::uint64_t>(nearest);
    }
    return static_cast<std::uint64_t>(std::ceil(x));
}

/** The mne_acq timebase of a clock, phase-locked as the clock says. */
StreamTimebase timebase_of(const SourceClock& clock) noexcept
{
    StreamTimebase timebase;
    timebase.domain = clock.domain;
    timebase.ticksPerSecond = clock.ticks_per_second;
    timebase.ticksPerSample = clock.ticks_per_sample;
    timebase.originTick = clock.origin_tick;
    timebase.lock = clock.phase_locked ? ClockLockState::PhaseLocked : ClockLockState::Free;
    return timebase;
}

/**
 * A bounded ring that any thread writes to and the control side reads (D. Vyukov's bounded queue): a slot is
 * claimed with a compare-and-swap of the write position and published by its sequence number. No allocation and
 * no lock after construction; a full ring drops the event and counts it.
 */
class EventRing
{
public:
    explicit EventRing(std::size_t capacity)
    : m_cells(std::make_unique<Cell[]>(capacity))
    , m_mask(capacity - 1)
    {
        for (std::size_t i = 0; i < capacity; ++i) {
            m_cells[i].sequence.store(i, std::memory_order_relaxed);
        }
    }

    bool push(const ExecutionEvent& event) noexcept
    {
        std::size_t position = m_enqueue.load(std::memory_order_relaxed);
        for (;;) {
            Cell& cell = m_cells[position & m_mask];
            const std::size_t sequence = cell.sequence.load(std::memory_order_acquire);
            const auto difference = static_cast<std::ptrdiff_t>(sequence) - static_cast<std::ptrdiff_t>(position);
            if (difference == 0) {
                if (m_enqueue.compare_exchange_weak(position, position + 1, std::memory_order_relaxed)) {
                    cell.event = event;
                    cell.sequence.store(position + 1, std::memory_order_release);
                    return true;
                }
            } else if (difference < 0) {
                m_lost.fetch_add(1, std::memory_order_relaxed);
                return false;
            } else {
                position = m_enqueue.load(std::memory_order_relaxed);
            }
        }
    }

    bool pop(ExecutionEvent& event) noexcept
    {
        std::size_t position = m_dequeue.load(std::memory_order_relaxed);
        for (;;) {
            Cell& cell = m_cells[position & m_mask];
            const std::size_t sequence = cell.sequence.load(std::memory_order_acquire);
            const auto difference = static_cast<std::ptrdiff_t>(sequence) - static_cast<std::ptrdiff_t>(position + 1);
            if (difference == 0) {
                if (m_dequeue.compare_exchange_weak(position, position + 1, std::memory_order_relaxed)) {
                    event = cell.event;
                    cell.sequence.store(position + m_mask + 1, std::memory_order_release);
                    return true;
                }
            } else if (difference < 0) {
                return false;
            } else {
                position = m_dequeue.load(std::memory_order_relaxed);
            }
        }
    }

    [[nodiscard]] std::uint64_t lost() const noexcept
    {
        return m_lost.load(std::memory_order_relaxed);
    }

private:
    struct Cell
    {
        std::atomic<std::size_t> sequence{0};
        ExecutionEvent event{};
    };

    std::unique_ptr<Cell[]> m_cells;
    std::size_t m_mask;
    alignas(64) std::atomic<std::size_t> m_enqueue{0};
    alignas(64) std::atomic<std::size_t> m_dequeue{0};
    std::atomic<std::uint64_t> m_lost{0};
};

constexpr std::size_t kEventCapacity = 1024;

/**
 * A bounded ring with one writer and one reader at a time (Lamport's queue): no allocation and no lock after
 * construction; push() fails when it is full.
 */
template<class T>
class SingleWriterRing
{
public:
    explicit SingleWriterRing(std::size_t capacity)
    : m_items(std::make_unique<T[]>(capacity))
    , m_capacity(capacity)
    {
    }

    bool push(const T& item) noexcept MNE_NONBLOCKING
    {
        const std::size_t tail = m_tail.load(std::memory_order_relaxed);
        if (tail - m_head.load(std::memory_order_acquire) == m_capacity) {
            return false;
        }
        m_items[tail % m_capacity] = item;
        m_tail.store(tail + 1, std::memory_order_release);
        return true;
    }

    bool peek(T& item) const noexcept MNE_NONBLOCKING
    {
        const std::size_t head = m_head.load(std::memory_order_relaxed);
        if (head == m_tail.load(std::memory_order_acquire)) {
            return false;
        }
        item = m_items[head % m_capacity];
        return true;
    }

    void pop() noexcept MNE_NONBLOCKING
    {
        m_head.store(m_head.load(std::memory_order_relaxed) + 1, std::memory_order_release);
    }

private:
    std::unique_ptr<T[]> m_items;
    std::size_t m_capacity;
    alignas(64) std::atomic<std::size_t> m_head{0};
    alignas(64) std::atomic<std::size_t> m_tail{0};
};

/** A staged change on its way to the real-time thread. */
struct ParameterPost
{
    ParameterChange* change = nullptr; /**< Null for a change a rebuilt graph only reports. */
    std::uint64_t ticket = 0;
    std::uint64_t at = 0;
    std::uint32_t node = 0;
};

/** A committed change on its way back to the control side. */
struct ParameterDone
{
    ParameterChange* change = nullptr;
    std::uint64_t ticket = 0;
    std::uint64_t sample = 0;
    std::uint64_t block = 0;
};

/** What the control side remembers of a posted change until it is retired. */
struct ParameterPending
{
    std::size_t node = 0;
    std::string parameter;
    NodeParameterValue value;
    bool restarted = false;
};

/** Tickets of parameter changes, unique in the process, so the graphs of one executor never repeat one. */
std::atomic<std::uint64_t> g_parameterTickets{0};

/** One timed call of a node's process(), or one block (node kBlock), in ticks of the cycle counter. */
struct TimingRecord
{
    static constexpr std::uint32_t kBlock = 0xFFFFFFFFU;

    std::uint32_t node = kBlock;
    std::uint64_t block = 0;
    std::uint64_t start = 0;
    std::uint64_t end = 0;
};

/**
 * A ring with one writer at a time (the thread that runs a lane, an isolated node or the block) and one reader (the
 * control side, under the graph's timing mutex). No allocation and no lock after construction; when the ring is
 * full, the record is counted as lost.
 */
class TimingRing
{
public:
    explicit TimingRing(std::size_t capacity)
    : m_records(std::make_unique<TimingRecord[]>(capacity))
    , m_mask(capacity - 1)
    {
    }

    void push(const TimingRecord& record) noexcept MNE_NONBLOCKING
    {
        const std::size_t head = m_head.load(std::memory_order_relaxed);
        if (head - m_tail.load(std::memory_order_acquire) > m_mask) {
            m_lost.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        m_records[head & m_mask] = record;
        m_head.store(head + 1, std::memory_order_release);
    }

    template<class Visit>
    std::size_t drain(Visit&& visit)
    {
        const std::size_t tail = m_tail.load(std::memory_order_relaxed);
        const std::size_t head = m_head.load(std::memory_order_acquire);
        for (std::size_t i = tail; i != head; ++i) {
            visit(m_records[i & m_mask]);
        }
        m_tail.store(head, std::memory_order_release);
        return head - tail;
    }

    [[nodiscard]] std::uint64_t lost() const noexcept
    {
        return m_lost.load(std::memory_order_relaxed);
    }

private:
    std::unique_ptr<TimingRecord[]> m_records;
    std::size_t m_mask;
    alignas(64) std::atomic<std::size_t> m_head{0};
    alignas(64) std::atomic<std::size_t> m_tail{0};
    std::atomic<std::uint64_t> m_lost{0};
};

constexpr std::size_t kTimingCapacity = 4096;

/** @return @p ticks of the cycle counter in whole nanoseconds, with the factor read on the control side. */
inline std::int64_t ticks_to_ns(std::uint64_t ticks, double nsPerTick) noexcept MNE_NONBLOCKING
{
    return static_cast<std::int64_t>(static_cast<double>(ticks) * nsPerTick);
}

/** Run-time state of a node, shared with the thread of an isolated node. */
struct StepRuntime
{
    std::atomic<NodeState> state{NodeState::Active}; /**< Active, Bypassed or Stopped; Degraded is computed. */
    std::atomic<std::int64_t> startedNs{0};          /**< Nodes with a hang timeout: start of the running call on the steady clock, 0 between calls. */
    std::atomic<std::uint64_t> calls{0};
    std::atomic<std::uint64_t> errors{0};
    std::atomic<std::uint64_t> overruns{0};
    std::atomic<std::uint64_t> skipped{0};
    std::atomic<std::uint64_t> dropped{0};
    std::atomic<std::int64_t> lastNs{0};
    std::atomic<std::int64_t> longestNs{0};
    std::atomic<std::int64_t> totalNs{0};
    std::atomic<std::uint64_t> hangReported{0}; /**< calls of the call last reported as hung. */
    std::uint32_t streak = 0;                   /**< Overruns in a row; written by the thread that runs the node. */
    bool dropping = false;                      /**< Isolated: blocks are dropped now; written by the posting thread. */
};

/** The node's state after the watchdog acted on it, as its policy says; essential nodes are only reported. */
NodeState watchdog_state(const NodePolicy& policy, bool essential) noexcept
{
    if (essential || policy.overrun == OverrunAction::Report) {
        return NodeState::Active;
    }
    return policy.overrun == OverrunAction::Bypass ? NodeState::Bypassed : NodeState::Stopped;
}

/** Bypasses or stops a node as the watchdog decided, once, and reports it. */
void apply_watchdog(StepRuntime& rt, NodeState next, EventRing& events, std::uint32_t node, std::uint64_t block) noexcept
{
    NodeState expected = NodeState::Active;
    if (next != NodeState::Active && rt.state.compare_exchange_strong(expected, next, std::memory_order_acq_rel)) {
        events.push({next == NodeState::Bypassed ? ExecutionEventKind::Bypassed : ExecutionEventKind::Stopped, node, block, 0});
    }
}

/** Records the time of one call and lets the watchdog act on overruns. */
void account(StepRuntime& rt, const NodePolicy& policy, bool essential, std::int64_t ns, EventRing& events, std::uint32_t node, std::uint64_t block) noexcept
{
    rt.lastNs.store(ns, std::memory_order_relaxed);
    rt.totalNs.fetch_add(ns, std::memory_order_relaxed);
    if (ns > rt.longestNs.load(std::memory_order_relaxed)) {
        rt.longestNs.store(ns, std::memory_order_relaxed);
    }
    if (policy.budget.count() > 0 && ns > policy.budget.count()) {
        rt.overruns.fetch_add(1, std::memory_order_relaxed);
        if (++rt.streak == policy.overrun_limit) {
            events.push({ExecutionEventKind::Overrun, node, block, ns});
            apply_watchdog(rt, watchdog_state(policy, essential), events, node, block);
        }
    } else {
        rt.streak = 0;
    }
}

constexpr std::uint32_t kIdle = 0;
constexpr std::uint32_t kPosted = 1;
constexpr std::uint32_t kExit = 2;

/** An isolated node with copies of its inputs, its own outputs and the mailbox to its thread. */
struct IsolatedRunner
{
    std::shared_ptr<Node> node;
    std::shared_ptr<StepRuntime> rt;
    std::shared_ptr<EventRing> events;
    std::shared_ptr<TimingRing> timing; /**< Null without timing. */
    double nsPerTick = 1.0;
    NodePolicy policy;
    bool essential = false;
    std::uint32_t index = 0;
    std::vector<Eigen::MatrixXd> inputs;
    std::vector<Eigen::MatrixXd> outputs;
    std::vector<BlockView> inputViews;
    std::vector<BlockWriteView> outputViews;
    std::uint64_t block = 0;
    bool flushDenormals = false; /**< The denormal mode of the thread that posted the block. */
    std::atomic<std::uint32_t> mailbox{kIdle};
    std::atomic<bool> exited{false};
};

/** The thread of an isolated node: waits for a posted block, processes it, goes idle; ends on exit. */
void run_isolated(const std::shared_ptr<IsolatedRunner>& runner) noexcept
{
    IsolatedRunner& r = *runner;
    for (;;) {
        std::uint32_t mail = r.mailbox.load(std::memory_order_acquire);
        while (mail == kIdle) {
            r.mailbox.wait(kIdle, std::memory_order_acquire);
            mail = r.mailbox.load(std::memory_order_acquire);
        }
        if (mail == kExit) {
            break;
        }
        StepRuntime& rt = *r.rt;
        if (rt.state.load(std::memory_order_acquire) == NodeState::Active) {
            rt.calls.fetch_add(1, std::memory_order_relaxed);
            const bool hangWatch = r.policy.hang_timeout.count() > 0;
            const std::uint64_t start = CycleClock::now();
            if (hangWatch) {
                rt.startedNs.store(now_ns(), std::memory_order_release);
            }
            const DenormalFlushScope denormals(r.flushDenormals);
            const BlockResult done = r.node->process(r.inputViews, r.outputViews);
            const std::uint64_t end = CycleClock::now();
            if (hangWatch) {
                rt.startedNs.store(0, std::memory_order_release);
            }
            if (!done) {
                rt.errors.fetch_add(1, std::memory_order_relaxed);
            }
            account(rt, r.policy, r.essential, ticks_to_ns(end - start, r.nsPerTick), *r.events, r.index, r.block);
            if (r.timing) {
                r.timing->push({r.index, r.block, start, end});
            }
        }
        std::uint32_t posted = kPosted;
        r.mailbox.compare_exchange_strong(posted, kIdle, std::memory_order_acq_rel);
    }
    r.exited.store(true, std::memory_order_release);
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS NodeGraph
//=============================================================================================================

NodeGraph& NodeGraph::add(std::string id, std::shared_ptr<Node> node, JSONObject attributes, std::string type)
{
    Entry entry;
    entry.id = std::move(id);
    entry.node = std::move(node);
    entry.attributes = std::move(attributes);
    entry.type = std::move(type);
    m_nodes.push_back(std::move(entry));
    return *this;
}

//=============================================================================================================

NodeGraph& NodeGraph::connect(std::string_view from, std::string_view output, std::string_view to, std::string_view input)
{
    m_edges.push_back({std::string(from), std::string(output), std::string(to), std::string(input)});
    return *this;
}

//=============================================================================================================

NodeGraph& NodeGraph::connect(std::string_view from, std::string_view to)
{
    return connect(from, {}, to, {});
}

//=============================================================================================================

StringList NodeGraph::ids() const
{
    StringList ids;
    ids.reserve(m_nodes.size());
    for (const Entry& entry : m_nodes) {
        ids.push_back(entry.id);
    }
    return ids;
}

//=============================================================================================================

std::shared_ptr<Node> NodeGraph::node(std::string_view id) const
{
    const auto it = std::ranges::find(m_nodes, id, &Entry::id);
    return it == m_nodes.end() ? nullptr : it->node;
}

//=============================================================================================================

const JSONObject& NodeGraph::attributes(std::string_view id) const
{
    const auto it = std::ranges::find(m_nodes, id, &Entry::id);
    return it == m_nodes.end() ? no_attributes() : it->attributes;
}

//=============================================================================================================

std::string NodeGraph::type(std::string_view id) const
{
    const auto it = std::ranges::find(m_nodes, id, &Entry::id);
    return it == m_nodes.end() ? std::string() : it->type;
}

//=============================================================================================================

const std::vector<NodeGraph::Edge>& NodeGraph::edges() const
{
    return m_edges;
}


//=============================================================================================================

NodeGraph& NodeGraph::set_policy(std::string_view id, NodePolicy policy)
{
    const auto it = std::ranges::find(m_nodes, id, &Entry::id);
    if (it != m_nodes.end()) {
        it->policy = policy;
    }
    return *this;
}

//=============================================================================================================

NodePolicy NodeGraph::policy(std::string_view id) const
{
    const auto it = std::ranges::find(m_nodes, id, &Entry::id);
    return it == m_nodes.end() ? NodePolicy{} : it->policy;
}

//=============================================================================================================

NodeGraph& NodeGraph::set_clock(std::string_view id, SourceClock clock)
{
    const auto it = std::ranges::find(m_nodes, id, &Entry::id);
    if (it != m_nodes.end()) {
        it->clock = clock;
    }
    return *this;
}

//=============================================================================================================

std::optional<SourceClock> NodeGraph::clock(std::string_view id) const
{
    const auto it = std::ranges::find(m_nodes, id, &Entry::id);
    return it == m_nodes.end() ? std::nullopt : it->clock;
}

//=============================================================================================================

NodeGraph& NodeGraph::replace(std::string_view id, std::shared_ptr<Node> node, JSONObject attributes)
{
    const auto it = std::ranges::find(m_nodes, id, &Entry::id);
    if (it != m_nodes.end()) {
        it->node = std::move(node);
        it->attributes = std::move(attributes);
    }
    return *this;
}

//=============================================================================================================
// DEFINE MEMBER METHODS CompiledGraph
//=============================================================================================================

/** The output buffer of one port, allocated for the longest block of its source. */
struct CompiledGraph::Buffer
{
    std::size_t node = 0;   /**< Step that writes it. */
    int port = 0;           /**< Its output port. */
    std::size_t source = 0; /**< Source whose blocks flow through it. */
    SignalInfo signal;
    Eigen::MatrixXd data;
};

/** One node of the schedule: its buffers and views, its dependencies, its policy and its run-time state. */
struct CompiledGraph::Step
{
    std::vector<int> inputs;  /**< Buffer per input port. */
    std::vector<int> outputs; /**< Buffer per output port. */
    std::vector<BlockView> inputViews;
    std::vector<BlockWriteView> outputViews;
    std::size_t source = 0;           /**< Source it is fed by. */
    std::vector<std::size_t> readers; /**< Steps that read from it, each once. */
    int predecessors = 0;             /**< Steps it reads from, each once. */
    NodePolicy policy;
    bool essential = false; /**< Never degraded, bypassed or stopped: the policy says so, or a source. */
    Eigen::Index units = 0; /**< partition_units() when it runs on a team, else 0. */
    std::size_t team = 1;   /**< Partitions of its team. */
    int shedLevel = 0;      /**< Degradation level, its own or the lowest of the steps it reads from; 0: never. */
    std::size_t cause = 0;  /**< Step whose policy decides how it is degraded. */
    std::shared_ptr<StepRuntime> rt = std::make_shared<StepRuntime>();
    std::shared_ptr<IsolatedRunner> isolated; /**< Set for an isolated node. */
    std::thread isolatedThread;               /**< Its thread. */
    PersonOutput person = PersonOutput::None; /**< What it delivers to a person. */
    std::vector<std::size_t> guards;          /**< Outputs to a person that read from it, directly or not, itself included. */
    int confidence = -1;                      /**< Buffer of its confidence port, if it has a confidence threshold; else -1. */
    std::atomic<std::uint64_t> incident{0};   /**< Outputs to a person: 0, or the incident they are in (pack_incident()). */
    std::atomic<bool> tripped{false};         /**< Outputs to a person: a cause of an incident occurred in this block. */
    std::unique_ptr<OutputState> output;      /**< Outputs to a person: their risk controls and buffers. */
    std::atomic<int> pending{0};              /**< Steps it still waits for in this block. */
    std::atomic<bool> claimed{false};         /**< A lane took it in this block. */
    std::atomic<std::uint8_t> result{0};      /**< This block: 0, or 1 + the error code. */
    std::vector<bool> read;                   /**< Per output port, whether anyone reads it (Node::set_outputs_read()). */
};

/** A source and what it delivers in the current block. */
struct CompiledGraph::SourceState
{
    std::size_t step = 0;
    SourceNode* node = nullptr;
    Eigen::Index maxSamples = 0; /**< Longest block. */
    double sfreq = 0.0;
    SourceClock clock;
    bool exact = false;      /**< Follows the reference by map_range_exact(). */
    long double ratio = 1.0; /**< Its rate over the reference's, for nominal alignment. */
    bool active = false;     /**< Has samples in this block. */
    bool ended = false;
    std::uint64_t first = 0;
    Eigen::Index samples = 0;
    std::uint64_t lastFirst = 0; /**< Of the last block it delivered, for output(). */
    Eigen::Index lastSamples = 0;
    bool delivered = false;
    std::atomic<std::uint64_t> blocks{0};
    std::atomic<std::uint64_t> total{0};
    std::atomic<std::uint64_t> empty{0};
    std::atomic<std::uint64_t> discarded{0};
    std::atomic<std::uint64_t> errors{0};
};

/** Pool, lanes, degradation, events and counters. */
struct CompiledGraph::Runtime
{
    std::shared_ptr<ThreadPool> pool;
    std::size_t count = 0;       /**< Steps. */
    std::size_t sourceCount = 0; /**< Sources. */
    std::size_t lanes = 1;       /**< Lanes of process(); 1 runs the steps in order. */
    std::vector<int> levels;     /**< Distinct degradation levels, ascending. */
    std::atomic<int> degradation{0};
    std::shared_ptr<EventRing> events = std::make_shared<EventRing>(kEventCapacity);
    std::atomic<std::uint64_t> blocks{0};
    bool watched = false;
    std::vector<double> zeros;                            /**< What an output to a person in silence receives: enough zeros for its largest input. */
    double nsPerTick = 1.0;                               /**< Of the cycle counter, read at compile(). */
    bool timing = false;                                  /**< CompileOptions::timing. */
    std::vector<std::shared_ptr<TimingRing>> timingRings; /**< One per lane, then one for the blocks. */
    mutable std::mutex timingMutex;                       /**< Serialises the control side's reading of the rings. */
    std::vector<DurationHistogram> nodeTimes;             /**< Per step, filled by collect_timing(). */
    DurationHistogram blockTimes;                         /**< Per block, filled by collect_timing(). */
    /** Of the current block, from the budget of process(); max() for none. */
    std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::time_point::max();
    alignas(64) std::atomic<std::size_t> completed{0};
    alignas(64) std::atomic<std::size_t> running{0};
    SingleWriterRing<ParameterPost> mailbox{kParameterCapacity};   /**< Control side -> real-time thread. */
    SingleWriterRing<ParameterDone> committed{kParameterCapacity}; /**< Real-time thread -> control side. */
    mutable std::mutex parameterMutex;                             /**< Serialises the control side of parameter changes. */
    std::map<std::uint64_t, ParameterPending> pending;             /**< Posted and not yet retired, by ticket. */
    std::vector<ParameterCommit> reports;                          /**< Retired by set_parameter() and not yet reported. */
};

//=============================================================================================================

CompiledGraph::CompiledGraph()
: m_runtime(std::make_unique<Runtime>())
{
}

//=============================================================================================================

CompiledGraph::~CompiledGraph()
{
    // Changes never committed, or committed and never retired, are released here on the control side
    ParameterPost post;
    while (m_runtime->mailbox.peek(post)) {
        const std::unique_ptr<ParameterChange> released(post.change);
        m_runtime->mailbox.pop();
    }
    ParameterDone done;
    while (m_runtime->committed.peek(done)) {
        const std::unique_ptr<ParameterChange> released(done.change);
        m_runtime->committed.pop();
    }
    if (!m_steps) {
        return;
    }
    for (std::size_t k = 0; k < m_runtime->count; ++k) {
        Step& step = m_steps[k];
        if (!step.isolated || !step.isolatedThread.joinable()) {
            continue;
        }
        step.isolated->mailbox.store(kExit, std::memory_order_release);
        step.isolated->mailbox.notify_one();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
        while (!step.isolated->exited.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        if (step.isolated->exited.load(std::memory_order_acquire)) {
            step.isolatedThread.join();
        } else {
            step.isolatedThread.detach(); // a node that hangs for good: its thread keeps what it needs alive
        }
    }
}

//=============================================================================================================

EngineExpected<std::shared_ptr<CompiledGraph>> CompiledGraph::compile(const NodeGraph& graph, const CompileOptions& options)
{
    if (options.block_size <= 0) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("block size {} is not positive", options.block_size));
    }
    const StringList ids = graph.ids();
    const std::size_t count = ids.size();
    std::vector<std::shared_ptr<Node>> nodes(count);
    std::vector<NodeSpec> specs(count);
    for (std::size_t i = 0; i < count; ++i) {
        if (std::count(ids.begin(), ids.end(), ids[i]) > 1) {
            return engine_error(EngineErrorCode::InvalidGraph, std::format("node id '{}' is used twice", ids[i]));
        }
        nodes[i] = graph.node(ids[i]);
        if (!nodes[i]) {
            return engine_error(EngineErrorCode::InvalidGraph, std::format("node '{}' is null", ids[i]));
        }
        for (std::size_t j = 0; j < i; ++j) {
            if (nodes[j] == nodes[i]) {
                return engine_error(EngineErrorCode::InvalidGraph, std::format("nodes '{}' and '{}' are the same instance", ids[j], ids[i]));
            }
        }
        specs[i] = nodes[i]->spec();
    }

    // Resolve every connection to (node, port) pairs; each input is connected exactly once
    struct Link
    {
        std::size_t from = 0;
        int output = -1;
    };
    std::vector<std::vector<Link>> links(count);
    std::vector<std::vector<bool>> connected(count);
    for (std::size_t i = 0; i < count; ++i) {
        links[i].resize(specs[i].inputs.size());
        connected[i].assign(specs[i].inputs.size(), false);
    }
    const auto find = [&ids](std::string_view id) {
        return static_cast<std::size_t>(std::distance(ids.begin(), std::ranges::find(ids, id)));
    };
    for (const NodeGraph::Edge& edge : graph.edges()) {
        const std::size_t from = find(edge.from);
        const std::size_t to = find(edge.to);
        if (from == count || to == count) {
            return engine_error(EngineErrorCode::InvalidGraph, std::format("connection {} -> {} names an unknown node", edge.from, edge.to));
        }
        const int output = port_index(specs[from].outputs, edge.output);
        const int input = port_index(specs[to].inputs, edge.input);
        if (output < 0 || input < 0) {
            return engine_error(EngineErrorCode::InvalidGraph, std::format("connection {}.{} -> {}.{} names an unknown port", edge.from, edge.output.empty() ? "<only output>" : edge.output, edge.to, edge.input.empty() ? "<only input>" : edge.input));
        }
        if (connected[to][static_cast<std::size_t>(input)]) {
            return engine_error(EngineErrorCode::InvalidGraph, std::format("input {}.{} is connected twice", edge.to, specs[to].inputs[static_cast<std::size_t>(input)]));
        }
        connected[to][static_cast<std::size_t>(input)] = true;
        links[to][static_cast<std::size_t>(input)] = {from, output};
    }

    std::vector<std::size_t> sourceNodes;
    for (std::size_t i = 0; i < count; ++i) {
        for (std::size_t p = 0; p < connected[i].size(); ++p) {
            if (!connected[i][p]) {
                return engine_error(EngineErrorCode::InvalidGraph, std::format("input {}.{} is not connected", ids[i], specs[i].inputs[p]));
            }
        }
        if (!specs[i].inputs.empty()) {
            continue;
        }
        if (!std::dynamic_pointer_cast<SourceNode>(nodes[i])) {
            return engine_error(EngineErrorCode::InvalidGraph, std::format("node '{}' has no inputs but is no source", ids[i]));
        }
        sourceNodes.push_back(i);
    }
    if (sourceNodes.empty()) {
        return engine_error(EngineErrorCode::InvalidGraph, "the graph has no source");
    }
    if (!options.reference.empty()) {
        const auto reference = std::ranges::find_if(sourceNodes, [&](std::size_t i) { return ids[i] == options.reference; });
        if (reference == sourceNodes.end()) {
            return engine_error(EngineErrorCode::InvalidGraph, std::format("the reference '{}' is no source of the graph", options.reference));
        }
        std::rotate(sourceNodes.begin(), reference, reference + 1);
    }

    // Kahn's algorithm; among ready nodes the one added first runs first
    std::vector<std::size_t> pending(count);
    std::vector<std::vector<std::size_t>> readers(count);
    for (std::size_t i = 0; i < count; ++i) {
        pending[i] = links[i].size();
        for (const Link& link : links[i]) {
            readers[link.from].push_back(i);
        }
    }
    std::vector<std::size_t> order;
    std::vector<bool> done(count, false);
    while (order.size() < count) {
        std::size_t next = count;
        for (std::size_t i = 0; i < count && next == count; ++i) {
            if (!done[i] && pending[i] == 0) {
                next = i;
            }
        }
        if (next == count) {
            return engine_error(EngineErrorCode::InvalidGraph, "the graph has a cycle");
        }
        done[next] = true;
        order.push_back(next);
        for (const std::size_t reader : readers[next]) {
            --pending[reader];
        }
    }

    // Safety (T14.6, D36): paths from a model to a stimulation output are listed, and refused if the application says
    // so; outputs to a person are neither sources nor isolated
    std::vector<StringList> stimulationPaths;
    for (const std::vector<std::size_t>& path : find_model_stimulation_paths(specs, readers)) {
        StringList route;
        route.reserve(path.size());
        for (const std::size_t n : path) {
            route.push_back(ids[n]);
        }
        stimulationPaths.push_back(std::move(route));
    }
    if (options.safety.model_to_stimulation == ModelStimulationRule::Refuse && !stimulationPaths.empty()) {
        const StringList& path = stimulationPaths.front();
        std::string route;
        for (const std::string& id : path) {
            route += route.empty() ? id : " -> " + id;
        }
        return engine_error(EngineErrorCode::InvalidGraph, std::format("model node '{}' reaches the stimulation output '{}' ({}); the safety policy "
                                                                       "refuses stimulation driven by a model",
                                                                       path.front(), path.back(), route));
    }
    for (std::size_t i = 0; i < count; ++i) {
        const NodeSpec& spec = specs[i];
        const NodePolicy policy = graph.policy(ids[i]);
        if (spec.person_output != PersonOutput::None && (spec.inputs.empty() || policy.isolated)) {
            return engine_error(EngineErrorCode::InvalidGraph, std::format("output to a person '{}' can be neither a source nor isolated", ids[i]));
        }
        if (!spec.confidence.empty() && (!spec.model || port_index(spec.outputs, spec.confidence) < 0)) {
            return engine_error(EngineErrorCode::InvalidGraph, std::format("confidence port '{}' of node '{}' is no output of a model", spec.confidence, ids[i]));
        }
        const OutputLimit& limit = policy.output.limit;
        if (!(limit.amplitude >= 0.0 && limit.energy >= 0.0 && limit.window.count() >= 0) || !std::isfinite(limit.amplitude) || !std::isfinite(limit.energy) ||
            (limit.energy > 0.0 && limit.window.count() == 0)) {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("output limit of node '{}' is negative or has an energy cap without a window", ids[i]));
        }
        if (spec.person_output == PersonOutput::None && policy.output != OutputSafety{}) {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("node '{}' has output safety settings but is no output to a person", ids[i]));
        }
        const OutputSafety& output = policy.output;
        if (options.safety.handler == nullptr && (output.on_fault == SafetyReaction::Handler || output.on_deadline == SafetyReaction::Handler || output.on_confidence == SafetyReaction::Handler || output.on_limit == SafetyReaction::Handler)) {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("output '{}' reacts with a handler, but the safety policy has none", ids[i]));
        }
        if (!(policy.confidence_threshold >= 0.0 && policy.confidence_threshold <= 1.0) || (policy.confidence_threshold > 0.0 && spec.confidence.empty())) {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("confidence threshold {} of node '{}' is outside [0, 1] or the node has no "
                                                                               "confidence port",
                                                                               policy.confidence_threshold, ids[i]));
        }
    }

    // Every node is fed by one source: blocks of different sources have different lengths
    std::vector<std::size_t> sourceOf(count, 0);
    for (const std::size_t i : order) {
        const auto own = std::ranges::find(sourceNodes, i);
        if (own != sourceNodes.end()) {
            sourceOf[i] = static_cast<std::size_t>(std::distance(sourceNodes.begin(), own));
            continue;
        }
        sourceOf[i] = sourceOf[links[i].front().from];
        for (const Link& link : links[i]) {
            if (sourceOf[link.from] != sourceOf[i]) {
                return engine_error(EngineErrorCode::InvalidGraph,
                                    std::format("node '{}' reads from the sources '{}' and '{}'; a node reads from the nodes of one source", ids[i],
                                                ids[sourceNodes[sourceOf[i]]], ids[sourceNodes[sourceOf[link.from]]]));
            }
        }
    }

    auto compiled = std::shared_ptr<CompiledGraph>(new CompiledGraph());
    Runtime& runtime = *compiled->m_runtime;
    runtime.count = count;
    runtime.sourceCount = sourceNodes.size();
    runtime.pool = options.pool;
    runtime.nsPerTick = CycleClock::ns_per_tick();
    runtime.timing = options.timing;
    if (runtime.timing) {
        runtime.nodeTimes.resize(count);
    }
    compiled->m_blockSize = options.block_size;
    compiled->m_steps = std::make_unique<Step[]>(count);
    compiled->m_sources = std::make_unique<SourceState[]>(sourceNodes.size());
    compiled->m_source = std::static_pointer_cast<SourceNode>(nodes[sourceNodes.front()]);
    std::vector<std::size_t> position(count);
    for (std::size_t k = 0; k < count; ++k) {
        position[order[k]] = k;
    }

    // Prepares a node unless it is prepared for the same inputs and length (it runs in another graph: keeps its state)
    const auto prepare = [&](std::size_t i, const std::vector<SignalInfo>& inputs, Eigen::Index samples) -> EngineExpected<std::vector<SignalInfo>> {
        Node& node = *nodes[i];
        if (node.m_preparedSamples == samples && node.m_preparedInputs == inputs) {
            return node.m_preparedOutputs;
        }
        if (options.running && options.running->index_of(ids[i]) < options.running->m_nodes.size() &&
            options.running->m_nodes[options.running->index_of(ids[i])] == nodes[i]) {
            return engine_error(EngineErrorCode::InvalidGraph, std::format("node '{}' runs in the running graph with other inputs or another block "
                                                                           "size; a swapped-in graph needs a new instance of it",
                                                                           ids[i]));
        }
        auto prepared = node.prepare(inputs, samples);
        if (!prepared) {
            return engine_error(prepared.error().code, std::format("node '{}': {}", ids[i], prepared.error().message));
        }
        if (prepared->size() != specs[i].outputs.size()) {
            return engine_error(EngineErrorCode::Failed, std::format("node '{}' prepared {} outputs for {} ports", ids[i], prepared->size(), specs[i].outputs.size()));
        }
        node.m_preparedInputs = inputs;
        node.m_preparedOutputs = *prepared;
        node.m_preparedSamples = samples;
        return prepared;
    };

    // Sources: the reference forms blocks of block_size; the others get room for their span of a block, twice
    for (std::size_t s = 0; s < sourceNodes.size(); ++s) {
        const std::size_t i = sourceNodes[s];
        SourceState& state = compiled->m_sources[s];
        state.step = position[i];
        state.node = static_cast<SourceNode*>(nodes[i].get());
        state.clock = graph.clock(ids[i]).value_or(state.node->clock());
        Eigen::Index samples = options.block_size;
        if (s > 0) {
            if (nodes[i]->m_preparedSamples <= 0 || nodes[i]->m_preparedOutputs.size() != 1) {
                auto probe = prepare(i, {}, options.block_size);
                if (!probe) {
                    return std::unexpected(probe.error());
                }
            }
            const double sfreq = nodes[i]->m_preparedOutputs.empty() ? 0.0 : nodes[i]->m_preparedOutputs.front().sfreq;
            const SourceState& reference = compiled->m_sources[0];
            if (sfreq <= 0.0 || reference.sfreq <= 0.0) {
                return engine_error(EngineErrorCode::InvalidGraph, std::format("source '{}' or the reference has no sampling rate", ids[i]));
            }
            state.exact = reference.clock.phase_locked && state.clock.phase_locked && reference.clock.domain != 0 &&
                reference.clock.domain == state.clock.domain && state.clock.ticks_per_sample > 0 && reference.clock.ticks_per_sample > 0;
            state.ratio = state.exact ? static_cast<long double>(reference.clock.ticks_per_sample) / static_cast<long double>(state.clock.ticks_per_sample)
                                      : static_cast<long double>(sfreq) / static_cast<long double>(reference.sfreq);
            samples = 2 * (static_cast<Eigen::Index>(std::ceil(static_cast<long double>(options.block_size) * state.ratio)) + 1);
        }
        auto prepared = prepare(i, {}, samples);
        if (!prepared) {
            return std::unexpected(prepared.error());
        }
        state.maxSamples = samples;
        state.sfreq = prepared->empty() ? 0.0 : prepared->front().sfreq;
        if (s == 0 && state.sfreq <= 0.0 && sourceNodes.size() > 1) {
            return engine_error(EngineErrorCode::InvalidGraph, std::format("the reference '{}' has no sampling rate", ids[i]));
        }
    }

    // Prepare in order: each node sees the outputs of the nodes it reads from
    for (std::size_t k = 0; k < count; ++k) {
        const std::size_t i = order[k];
        Step& step = compiled->m_steps[k];
        step.source = sourceOf[i];
        const Eigen::Index samples = compiled->m_sources[step.source].maxSamples;
        std::vector<SignalInfo> inputs;
        for (const Link& link : links[i]) {
            const Step& producer = compiled->m_steps[position[link.from]];
            const int buffer = producer.outputs[static_cast<std::size_t>(link.output)];
            inputs.push_back(compiled->m_buffers[static_cast<std::size_t>(buffer)].signal);
            step.inputs.push_back(buffer);
        }
        auto prepared = prepare(i, inputs, samples);
        if (!prepared) {
            return std::unexpected(prepared.error());
        }
        const std::vector<SignalInfo>& outputs = *prepared;
        for (std::size_t p = 0; p < outputs.size(); ++p) {
            if (outputs[p].channels < 0) {
                return engine_error(EngineErrorCode::Failed, std::format("node '{}' prepared a negative channel count", ids[i]));
            }
            step.outputs.push_back(static_cast<int>(compiled->m_buffers.size()));
            Buffer buffer;
            buffer.node = k;
            buffer.port = static_cast<int>(p);
            buffer.source = step.source;
            buffer.signal = outputs[p];
            buffer.data = Eigen::MatrixXd::Zero(outputs[p].channels, samples);
            compiled->m_buffers.push_back(std::move(buffer));
        }
        step.inputViews.resize(step.inputs.size());
        step.outputViews.resize(step.outputs.size());
        compiled->m_order.push_back(ids[i]);
        compiled->m_nodes.push_back(nodes[i]);
        compiled->m_attributes.push_back(graph.attributes(ids[i]));
        compiled->m_types.push_back(graph.type(ids[i]));
        compiled->m_allocationFree = compiled->m_allocationFree && specs[i].allocation_free;
    }
    for (const std::size_t i : sourceNodes) {
        compiled->m_sourceIds.push_back(ids[i]);
    }

    // Dependencies, policies, degradation order, teams and isolated nodes
    const bool teams = options.pool && options.team_size != 1;
    const std::size_t teamSize = options.team_size == 0 && options.pool ? options.pool->thread_count() + 1 : options.team_size;
    std::vector<std::size_t> depth(count, 0);
    for (std::size_t k = 0; k < count; ++k) {
        const std::size_t i = order[k];
        Step& step = compiled->m_steps[k];
        step.policy = graph.policy(ids[i]);
        const bool isSource = specs[i].inputs.empty();
        step.person = specs[i].person_output;
        step.essential = step.policy.essential || isSource || step.person != PersonOutput::None;
        if (step.policy.confidence_threshold > 0.0) {
            step.confidence = step.outputs[static_cast<std::size_t>(port_index(specs[i].outputs, specs[i].confidence))];
        }
        if (isSource && (step.policy.degradation_level != 0 || step.policy.isolated)) {
            return engine_error(EngineErrorCode::InvalidGraph, std::format("source '{}' can be neither degraded nor isolated", ids[i]));
        }
        std::vector<std::size_t> producers;
        for (const Link& link : links[i]) {
            const std::size_t producer = position[link.from];
            if (std::ranges::find(producers, producer) == producers.end()) {
                producers.push_back(producer);
            }
        }
        step.predecessors = static_cast<int>(producers.size());
        step.shedLevel = step.policy.degradation_level;
        step.cause = k;
        for (const std::size_t producer : producers) {
            Step& from = compiled->m_steps[producer];
            from.readers.push_back(k);
            depth[k] = std::max(depth[k], depth[producer] + 1);
            if (from.shedLevel > 0 && (step.shedLevel == 0 || from.shedLevel < step.shedLevel)) {
                step.shedLevel = from.shedLevel;
                step.cause = from.cause;
            }
        }
        if (step.essential && step.shedLevel > 0) {
            return engine_error(EngineErrorCode::InvalidGraph,
                                std::format("essential node '{}' would be degraded with '{}'; give the nodes it reads from degradation level 0", ids[i],
                                            compiled->m_order[step.cause]));
        }
        if (step.shedLevel > 0 && std::ranges::find(runtime.levels, step.shedLevel) == runtime.levels.end()) {
            runtime.levels.push_back(step.shedLevel);
        }
        runtime.watched = runtime.watched || step.policy.hang_timeout.count() > 0;
        if (teams && !step.policy.isolated) {
            const Eigen::Index units = nodes[i]->partition_units();
            if (units >= 2 && teamSize >= 2) {
                step.units = units;
                step.team = std::min(teamSize, static_cast<std::size_t>(units));
            }
        }
    }
    std::ranges::sort(runtime.levels);

    // Outputs to a person downstream of each node; readers come later in the order, so their guards are complete
    std::size_t zeros = 0;
    for (std::size_t k = count; k-- > 0;) {
        Step& step = compiled->m_steps[k];
        if (step.person != PersonOutput::None) {
            step.guards.push_back(k);
            for (const int input : step.inputs) {
                const Eigen::MatrixXd& data = compiled->m_buffers[static_cast<std::size_t>(input)].data;
                zeros = std::max(zeros, static_cast<std::size_t>(data.rows() * data.cols()));
            }
        }
        if (step.person != PersonOutput::None) {
            auto output = std::make_unique<OutputState>();
            output->safety = step.policy.output;
            const Eigen::Index samples = compiled->m_sources[step.source].maxSamples;
            double sfreq = 0.0;
            for (const int input : step.inputs) {
                const Buffer& buffer = compiled->m_buffers[static_cast<std::size_t>(input)];
                output->copies.emplace_back(Eigen::MatrixXd::Zero(buffer.data.rows(), samples));
                output->last.emplace_back(Eigen::VectorXd::Zero(buffer.data.rows()));
                sfreq = std::max(sfreq, buffer.signal.sfreq);
            }
            output->copyViews.resize(output->copies.size());
            const OutputLimit& limit = output->safety.limit;
            if (limit.energy > 0.0) {
                if (sfreq <= 0.0) {
                    return engine_error(EngineErrorCode::InvalidParameter,
                                        std::format("output limit of node '{}': an energy cap needs a sampling rate", compiled->m_order[k]));
                }
                const double seconds = std::chrono::duration<double>(limit.window).count();
                output->dt = 1.0 / sfreq;
                output->window.assign(static_cast<std::size_t>(std::max<long long>(1, std::llround(seconds * sfreq))), 0.0);
                output->energies.assign(static_cast<std::size_t>(samples), 0.0);
            }
            if (output->safety.hold_on_underrun) {
                runtime.events->push({ExecutionEventKind::HoldDeclared, static_cast<std::uint32_t>(k), 0, 0});
            }
            step.output = std::move(output);
        }
        for (const std::size_t reader : step.readers) {
            for (const std::size_t guard : compiled->m_steps[reader].guards) {
                if (std::ranges::find(step.guards, guard) == step.guards.end()) {
                    step.guards.push_back(guard);
                }
            }
        }
    }
    runtime.zeros.assign(zeros, 0.0);
    compiled->m_modelStimulationPaths = std::move(stimulationPaths);
    compiled->m_graph = graph;
    compiled->m_options = options;
    compiled->m_options.running = nullptr;
    compiled->m_changed.resize(count);
    compiled->m_safety = options.safety;

    for (std::size_t k = 0; k < count; ++k) {
        Step& step = compiled->m_steps[k];
        if (!step.policy.isolated) {
            continue;
        }
        if (!step.readers.empty()) {
            return engine_error(EngineErrorCode::InvalidGraph, std::format("isolated node '{}' is read from; an isolated node runs on its own and "
                                                                           "must be a sink",
                                                                           compiled->m_order[k]));
        }
        auto runner = std::make_shared<IsolatedRunner>();
        runner->node = compiled->m_nodes[k];
        runner->rt = step.rt;
        runner->events = runtime.events;
        runner->timing = runtime.timing ? std::make_shared<TimingRing>(kTimingCapacity) : nullptr;
        runner->nsPerTick = runtime.nsPerTick;
        runner->policy = step.policy;
        runner->essential = step.essential;
        runner->index = static_cast<std::uint32_t>(k);
        const Eigen::Index samples = compiled->m_sources[step.source].maxSamples;
        for (const int input : step.inputs) {
            runner->inputs.emplace_back(Eigen::MatrixXd::Zero(compiled->m_buffers[static_cast<std::size_t>(input)].data.rows(), samples));
        }
        for (const int output : step.outputs) {
            runner->outputs.emplace_back(Eigen::MatrixXd::Zero(compiled->m_buffers[static_cast<std::size_t>(output)].data.rows(), samples));
        }
        runner->inputViews.resize(runner->inputs.size());
        runner->outputViews.resize(runner->outputs.size());
        step.isolated = runner;
        step.isolatedThread = std::thread([runner]() noexcept { run_isolated(runner); });
    }

    // Lanes: as many as nodes stand side by side at one depth, at most the pool's threads + 1
    if (options.pool && options.lanes != 1) {
        std::vector<std::size_t> width(count + 1, 0);
        std::size_t widest = 1;
        for (std::size_t k = 0; k < count; ++k) {
            widest = std::max(widest, ++width[depth[k]]);
        }
        const std::size_t limit = options.lanes == 0 ? options.pool->thread_count() + 1 : options.lanes;
        runtime.lanes = std::max<std::size_t>(1, std::min({widest, limit, count}));
    }
    if (runtime.timing) {
        runtime.timingRings.reserve(runtime.lanes + 1);
        for (std::size_t lane = 0; lane <= runtime.lanes; ++lane) {
            runtime.timingRings.push_back(std::make_shared<TimingRing>(kTimingCapacity));
        }
    }

    // Which outputs anyone reads: a node of the graph, the application (read_outputs) and, for a node the running graph
    // shares, what that graph reads until it is swapped out
    std::vector<std::vector<bool>> read(count);
    for (std::size_t i = 0; i < count; ++i) {
        read[i].assign(specs[i].outputs.size(), !options.read_outputs.has_value());
        for (const Link& link : links[i]) {
            read[link.from][static_cast<std::size_t>(link.output)] = true;
        }
    }
    for (const auto& [id, port] : options.read_outputs.value_or(std::vector<std::pair<std::string, std::string>>{})) {
        if (const std::size_t i = find(id); i < count) {
            if (const int p = port_index(specs[i].outputs, port); p >= 0) {
                read[i][static_cast<std::size_t>(p)] = true;
            }
        }
    }
    for (std::size_t k = 0; k < count; ++k) {
        const std::size_t i = order[k];
        if (options.running) {
            const std::size_t shared = options.running->index_of(ids[i]);
            if (shared < options.running->m_nodes.size() && options.running->m_nodes[shared] == nodes[i]) {
                const std::vector<bool>& before = options.running->m_steps[shared].read;
                for (std::size_t p = 0; p < read[i].size() && p < before.size(); ++p) {
                    read[i][p] = read[i][p] || before[p];
                }
            }
        }
        compiled->m_steps[k].read = read[i];
        nodes[i]->set_outputs_read(read[i]);
    }
    return compiled;
}

//=============================================================================================================

BlockResult CompiledGraph::acquire(std::chrono::nanoseconds timeout) noexcept
{
    const BlockResult ready = m_source->acquire(timeout);
    if (!ready || m_runtime->sourceCount == 1) {
        return ready;
    }
    const std::uint64_t first = m_source->acquired_first_sample();
    const std::uint64_t end = first + static_cast<std::uint64_t>(std::max<Eigen::Index>(0, std::min(m_source->acquired_samples(), m_blockSize)));
    for (std::size_t s = 1; s < m_runtime->sourceCount; ++s) {
        follow(s, first, end, timeout);
    }
    return {};
}

//=============================================================================================================

void CompiledGraph::follow(std::size_t index, std::uint64_t first, std::uint64_t end, std::chrono::nanoseconds timeout) noexcept
{
    SourceState& s = m_sources[index];
    s.active = false;
    if (s.ended) {
        s.empty.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    SampleRange span{nominal_sample(first, s.ratio), nominal_sample(end, s.ratio)};
    if (s.exact) {
        const auto exact = map_range_exact(timebase_of(m_sources[0].clock), timebase_of(s.clock), first, end);
        if (exact) {
            span = *exact;
        }
    }
    const auto delivered = [&s] {
        return s.node->acquired_first_sample() + static_cast<std::uint64_t>(std::max<Eigen::Index>(0, s.node->acquired_samples()));
    };
    const auto failed = [&s](EngineErrorCode code) {
        if (code == EngineErrorCode::EndOfStream) {
            s.ended = true;
        } else if (code != EngineErrorCode::Timeout) {
            s.errors.fetch_add(1, std::memory_order_relaxed);
        }
        s.empty.fetch_add(1, std::memory_order_relaxed);
    };
    // Samples before the span (a source that started earlier) are read and dropped
    if (delivered() < span.first) {
        const auto skip = static_cast<Eigen::Index>(std::min<std::uint64_t>(span.first - delivered(), static_cast<std::uint64_t>(s.maxSamples)));
        const BlockResult dropped = s.node->acquire_samples(skip, timeout);
        if (!dropped) {
            failed(dropped.error());
            return;
        }
        s.discarded.fetch_add(static_cast<std::uint64_t>(std::max<Eigen::Index>(0, s.node->acquired_samples())), std::memory_order_relaxed);
    }
    const std::uint64_t from = delivered();
    if (span.end <= from) {
        s.empty.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    const auto need = static_cast<Eigen::Index>(std::min<std::uint64_t>(span.end - from, static_cast<std::uint64_t>(s.maxSamples)));
    const BlockResult ready = s.node->acquire_samples(need, timeout);
    if (!ready) {
        failed(ready.error());
        return;
    }
    s.first = s.node->acquired_first_sample();
    s.samples = std::min(s.node->acquired_samples(), s.maxSamples);
    s.active = s.samples > 0;
    if (s.active) {
        s.blocks.fetch_add(1, std::memory_order_relaxed);
        s.total.fetch_add(static_cast<std::uint64_t>(s.samples), std::memory_order_relaxed);
    }
}

//=============================================================================================================

BlockResult CompiledGraph::process(std::chrono::nanoseconds budget) noexcept MNE_NONBLOCKING
{
    Runtime& runtime = *m_runtime;
    const std::uint64_t blockStart = runtime.timing ? CycleClock::now() : 0;
    runtime.deadline = budget.count() > 0 ? steady_now() + budget : std::chrono::steady_clock::time_point::max();
    SourceState& reference = m_sources[0];
    reference.first = m_source->acquired_first_sample();
    reference.samples = std::min(m_source->acquired_samples(), m_blockSize);
    reference.active = true;
    commit_due_parameters(reference.first, false);
    reference.blocks.fetch_add(1, std::memory_order_relaxed);
    reference.total.fetch_add(static_cast<std::uint64_t>(std::max<Eigen::Index>(0, reference.samples)), std::memory_order_relaxed);
    for (std::size_t k = 0; k < runtime.count; ++k) {
        Step& step = m_steps[k];
        step.pending.store(step.predecessors, std::memory_order_relaxed);
        step.claimed.store(false, std::memory_order_relaxed);
        step.result.store(0, std::memory_order_relaxed);
        step.tripped.store(false, std::memory_order_relaxed);
    }
    if (runtime.lanes > 1) {
        runtime.completed.store(0, std::memory_order_relaxed);
        runtime.running.store(0, std::memory_order_relaxed);
        // The pool's threads work on the block in the denormal mode of the thread that runs the graph
        const bool flush = denormals_flushed();
        // A lane still running at the deadline is reported by the nodes it runs; one that was late only after its
        // last node delayed no output, and the block's time tells the BlockExecutor
        static_cast<void>(run_partitions(
            *runtime.pool, runtime.lanes, runtime.lanes,
            [this, flush](std::size_t lane, std::size_t, std::size_t) noexcept {
                const DenormalFlushScope denormals(flush);
                run_lane(lane);
            },
            runtime.deadline));
    } else {
        for (std::size_t k = 0; k < runtime.count; ++k) {
            run_step(k, 0);
        }
    }

    BlockResult result;
    for (std::size_t k = 0; k < runtime.count && result; ++k) {
        const std::uint8_t code = m_steps[k].result.load(std::memory_order_relaxed);
        if (code != 0) {
            result = std::unexpected(static_cast<EngineErrorCode>(code - 1));
        }
    }
    for (std::size_t s = 0; s < runtime.sourceCount; ++s) {
        SourceState& state = m_sources[s];
        if (state.active) {
            state.lastFirst = state.first;
            state.lastSamples = state.samples;
            state.delivered = true;
        }
        state.active = false;
    }
    if (runtime.timing) {
        runtime.timingRings[runtime.lanes]->push({TimingRecord::kBlock, runtime.blocks.load(std::memory_order_relaxed), blockStart, CycleClock::now()});
    }
    runtime.blocks.fetch_add(1, std::memory_order_release);
    return result;
}

//=============================================================================================================

void CompiledGraph::run_lane(std::size_t lane) noexcept MNE_NONBLOCKING
{
    Runtime& runtime = *m_runtime;
    const std::size_t count = runtime.count;
    while (runtime.completed.load(std::memory_order_acquire) < count) {
        bool found = false;
        for (std::size_t k = 0; k < count && !found; ++k) {
            Step& step = m_steps[k];
            if (step.claimed.load(std::memory_order_relaxed) || step.pending.load(std::memory_order_acquire) != 0 ||
                step.claimed.exchange(true, std::memory_order_acq_rel)) {
                continue;
            }
            runtime.running.fetch_add(1, std::memory_order_acq_rel);
            run_step(k, lane);
            runtime.completed.fetch_add(1, std::memory_order_acq_rel);
            runtime.running.fetch_sub(1, std::memory_order_acq_rel);
            found = true;
        }
        if (!found) {
            // Nothing is ready: wait only while a running node may release one; its lane runs what it releases
            if (runtime.running.load(std::memory_order_acquire) == 0) {
                return;
            }
            cpu_relax();
        }
    }
}

//=============================================================================================================

bool CompiledGraph::degraded_now(std::size_t k) const noexcept MNE_NONBLOCKING
{
    const Step& step = m_steps[k];
    const int degradation = m_runtime->degradation.load(std::memory_order_relaxed);
    if (step.shedLevel == 0 || degradation == 0 || step.shedLevel > m_runtime->levels[static_cast<std::size_t>(degradation - 1)]) {
        return false;
    }
    const NodePolicy& cause = m_steps[step.cause].policy;
    if (cause.overload == OverloadAction::Decimate) {
        return m_runtime->blocks.load(std::memory_order_relaxed) % cause.decimation != 0;
    }
    return true;
}

//=============================================================================================================

void CompiledGraph::run_step(std::size_t k, std::size_t lane) noexcept MNE_NONBLOCKING
{
    Step& step = m_steps[k];
    StepRuntime& rt = *step.rt;
    const SourceState& feed = m_sources[step.source];
    std::uint8_t outcome = 0;
    if (!feed.active || degraded_now(k)) {
        rt.skipped.fetch_add(1, std::memory_order_relaxed);
    } else {
        const Eigen::Index samples = feed.samples;
        const std::uint64_t first = feed.first;
        for (std::size_t p = 0; p < step.inputs.size(); ++p) {
            Buffer& buffer = m_buffers[static_cast<std::size_t>(step.inputs[p])];
            step.inputViews[p] = BlockView(buffer.data.data(), buffer.data.rows(), samples, first, buffer.signal.sfreq);
        }
        for (std::size_t p = 0; p < step.outputs.size(); ++p) {
            Buffer& buffer = m_buffers[static_cast<std::size_t>(step.outputs[p])];
            step.outputViews[p] = BlockWriteView(buffer.data.data(), buffer.data.rows(), samples, first, buffer.signal.sfreq);
        }
        if (step.output) {
            deliver_to_person(k, samples, first);
        }
        const NodeState state = rt.state.load(std::memory_order_acquire);
        if (state != NodeState::Active && !step.guards.empty()) {
            report_incident(k, ExecutionEventKind::IncidentDeadline);
        }
        if (state == NodeState::Stopped) {
            for (const BlockWriteView& output : step.outputViews) {
                output.data().setZero();
            }
        } else if (state == NodeState::Bypassed) {
            for (std::size_t p = 0; p < step.outputViews.size(); ++p) {
                const BlockWriteView& output = step.outputViews[p];
                if (p == 0 && !step.inputViews.empty() && step.inputViews.front().channels() == output.channels()) {
                    output.data() = step.inputViews.front().data();
                } else {
                    output.data().setZero();
                }
            }
        } else if (step.isolated) {
            post_isolated(k, samples, first);
        } else {
            rt.calls.fetch_add(1, std::memory_order_relaxed);
            const bool hangWatch = step.policy.hang_timeout.count() > 0;
            const std::uint64_t start = CycleClock::now();
            if (hangWatch) {
                rt.startedNs.store(now_ns(), std::memory_order_release);
            }
            bool late = false;
            const BlockResult done = step.team > 1 ? run_team(k, late) : m_nodes[k]->process(step.inputViews, step.outputViews);
            const std::uint64_t end = CycleClock::now();
            if (hangWatch) {
                rt.startedNs.store(0, std::memory_order_release);
            }
            if (!done) {
                rt.errors.fetch_add(1, std::memory_order_relaxed);
                outcome = result_code(done);
                for (const BlockWriteView& output : step.outputViews) {
                    output.data().setZero();
                }
            }
            const std::uint64_t block = m_runtime->blocks.load(std::memory_order_relaxed);
            const std::int64_t spent = ticks_to_ns(end - start, m_runtime->nsPerTick); // one measurement: watchdog, deadline incident, timing
            account(rt, step.policy, step.essential, spent, *m_runtime->events, static_cast<std::uint32_t>(k), block);
            if (m_runtime->timing) {
                m_runtime->timingRings[lane]->push({static_cast<std::uint32_t>(k), block, start, end});
            }
            // Before the readers are released, so the outputs to a person downstream react in this block
            if (!step.guards.empty()) {
                const auto deadline = m_runtime->deadline;
                late = late || (deadline != std::chrono::steady_clock::time_point::max() && steady_now() > deadline);
                if (!done) {
                    report_incident(k, ExecutionEventKind::IncidentFault);
                } else if ((step.policy.budget.count() > 0 && spent > step.policy.budget.count()) || late) {
                    report_incident(k, ExecutionEventKind::IncidentDeadline);
                } else if (confidence_low(k, samples)) {
                    report_incident(k, ExecutionEventKind::IncidentConfidence);
                }
            }
            if (rt.state.load(std::memory_order_acquire) == NodeState::Stopped) {
                for (const BlockWriteView& output : step.outputViews) {
                    output.data().setZero();
                }
            }
        }
    }
    step.result.store(outcome, std::memory_order_relaxed);
    for (const std::size_t reader : step.readers) {
        m_steps[reader].pending.fetch_sub(1, std::memory_order_acq_rel);
    }
}

//=============================================================================================================

void CompiledGraph::report_incident(std::size_t k, ExecutionEventKind cause) noexcept MNE_NONBLOCKING
{
    for (const std::size_t guard : m_steps[k].guards) {
        raise_incident(guard, cause, k);
    }
}

//=============================================================================================================

void CompiledGraph::raise_incident(std::size_t output, ExecutionEventKind cause, std::size_t node) noexcept MNE_NONBLOCKING
{
    Step& step = m_steps[output];
    step.tripped.store(true, std::memory_order_release);
    std::uint64_t none = 0;
    if (step.incident.compare_exchange_strong(none, pack_incident(cause, node), std::memory_order_acq_rel)) {
        const std::uint64_t block = m_runtime->blocks.load(std::memory_order_relaxed);
        const auto index = static_cast<std::uint32_t>(output);
        m_runtime->events->push({cause, index, block, static_cast<std::int64_t>(node)});
        m_runtime->events->push({ExecutionEventKind::ReactionTaken, index, block, static_cast<std::int64_t>(reaction_to(step.output->safety, cause))});
    }
}

//=============================================================================================================

void CompiledGraph::deliver_to_person(std::size_t k, Eigen::Index samples, std::uint64_t first) noexcept MNE_NONBLOCKING
{
    Step& step = m_steps[k];
    OutputState& o = *step.output;
    const OutputLimit& limit = o.safety.limit;
    const auto n = static_cast<std::size_t>(samples);
    const std::uint64_t block = m_runtime->blocks.load(std::memory_order_relaxed);
    const auto to_copies = [&] {
        for (std::size_t p = 0; p < step.inputViews.size(); ++p) {
            const BlockView& input = step.inputViews[p];
            o.copyViews[p] = BlockWriteView(o.copies[p].data(), input.channels(), samples, first, input.sfreq());
            step.inputViews[p] = o.copyViews[p].view();
        }
    };

    // Clamp into the output's own copies of its inputs, which the other readers of the buffers never see
    if (limit.amplitude > 0.0) {
        std::size_t clamped = 0;
        for (std::size_t p = 0; p < step.inputViews.size(); ++p) {
            const double* from = step.inputViews[p].data().data();
            double* to = o.copies[p].data();
            const auto count = static_cast<std::size_t>(step.inputViews[p].channels()) * n;
            for (std::size_t i = 0; i < count; ++i) {
                double x = from[i];
                if (!(std::fabs(x) <= limit.amplitude)) {
                    x = std::isnan(x) ? 0.0 : std::copysign(limit.amplitude, x);
                    ++clamped;
                }
                to[i] = x;
            }
        }
        to_copies();
        if (clamped > 0 && !o.clamping) {
            m_runtime->events->push({ExecutionEventKind::Clamped, static_cast<std::uint32_t>(k), block, static_cast<std::int64_t>(clamped)});
        }
        o.clamping = clamped > 0;
    }

    // Energy of what the output would receive, and every window that ends in this block: over the cap, an incident
    const auto measure = [&] {
        std::fill(o.energies.begin(), o.energies.begin() + static_cast<std::ptrdiff_t>(n), 0.0);
        for (const BlockView& input : step.inputViews) {
            const double* x = input.data().data();
            const auto rows = static_cast<std::size_t>(input.channels());
            for (std::size_t t = 0; t < n; ++t) {
                for (std::size_t c = 0; c < rows; ++c) {
                    o.energies[t] += x[t * rows + c] * x[t * rows + c] * o.dt;
                }
            }
        }
    };
    const bool capped = limit.energy > 0.0;
    if (capped) {
        measure();
        const std::size_t length = o.window.size();
        double sum = o.sum;
        bool exceeds = false;
        for (std::size_t t = 0; t < n && !exceeds; ++t) {
            sum += o.energies[t] - (t >= length ? o.energies[t - length] : o.window[(o.position + t) % length]);
            exceeds = sum > limit.energy;
        }
        if (exceeds) {
            raise_incident(k, ExecutionEventKind::IncidentLimit, k);
        }
    }

    // An automatic resume in the first block without a cause; then the reaction to the incident, if one stands
    std::uint64_t incident = step.incident.load(std::memory_order_acquire);
    if (incident != 0 && o.safety.resume == ResumeMode::Automatic && !step.tripped.load(std::memory_order_acquire) &&
        step.incident.compare_exchange_strong(incident, 0, std::memory_order_acq_rel)) {
        m_runtime->events->push({ExecutionEventKind::Resumed, static_cast<std::uint32_t>(k), block, static_cast<std::int64_t>(ResumeMode::Automatic)});
        incident = 0;
    }
    if (incident != 0) {
        const auto cause = static_cast<ExecutionEventKind>(incident & 0xFFU);
        const SafetyReaction reaction = reaction_to(o.safety, cause);
        if (reaction == SafetyReaction::Silence) {
            // The output keeps running, on zeros, so its device plays silence instead of underrunning
            for (BlockView& input : step.inputViews) {
                input = BlockView(m_runtime->zeros.data(), input.channels(), samples, first, input.sfreq());
            }
        } else if (reaction == SafetyReaction::Hold) {
            to_copies();
            for (std::size_t p = 0; p < o.copyViews.size(); ++p) {
                double* to = o.copies[p].data();
                const auto rows = static_cast<std::size_t>(o.copyViews[p].channels());
                for (std::size_t t = 0; t < n; ++t) {
                    for (std::size_t c = 0; c < rows; ++c) {
                        to[t * rows + c] = o.last[p][static_cast<Eigen::Index>(c)];
                    }
                }
            }
        } else if (reaction == SafetyReaction::Handler) {
            if (limit.amplitude <= 0.0) {
                for (std::size_t p = 0; p < step.inputViews.size(); ++p) {
                    const double* from = step.inputViews[p].data().data();
                    std::copy_n(from, static_cast<std::size_t>(step.inputViews[p].channels()) * n, o.copies[p].data());
                }
                to_copies();
            }
            const SafetyIncident about{cause, static_cast<std::uint32_t>(k), static_cast<std::uint32_t>(incident >> 8U), block};
            m_safety.handler(m_safety.handler_context, about, o.copyViews);
        }
        if (capped && reaction != SafetyReaction::Continue) {
            measure();
        }
    }

    // What the output receives enters the energy window and becomes the last value it received
    if (capped) {
        const std::size_t length = o.window.size();
        for (std::size_t t = 0; t < n; ++t) {
            o.sum += o.energies[t] - o.window[o.position];
            o.window[o.position] = o.energies[t];
            o.position = (o.position + 1) % length;
        }
        o.sum = std::max(o.sum, 0.0);
    }
    if (n > 0) {
        for (std::size_t p = 0; p < step.inputViews.size(); ++p) {
            const BlockView& input = step.inputViews[p];
            const double* x = input.data().data() + (n - 1) * static_cast<std::size_t>(input.channels());
            std::copy_n(x, static_cast<std::size_t>(input.channels()), o.last[p].data());
        }
    }
}

//=============================================================================================================

bool CompiledGraph::confidence_low(std::size_t k, Eigen::Index samples) const noexcept MNE_NONBLOCKING
{
    const Step& step = m_steps[k];
    if (step.confidence < 0) {
        return false;
    }
    const Eigen::MatrixXd& data = m_buffers[static_cast<std::size_t>(step.confidence)].data;
    const double* values = data.data();
    const Eigen::Index count = data.rows() * samples;
    for (Eigen::Index i = 0; i < count; ++i) {
        // NaN counts as low
        if (!(values[i] >= step.policy.confidence_threshold)) {
            return true;
        }
    }
    return false;
}

//=============================================================================================================

BlockResult CompiledGraph::run_team(std::size_t k, bool& late) noexcept MNE_NONBLOCKING
{
    Step& step = m_steps[k];
    Node& node = *m_nodes[k];
    std::atomic<std::uint8_t> failure{0};
    const auto units = static_cast<std::size_t>(step.units);
    const bool flush = denormals_flushed();
    const auto partition = [&](std::size_t, std::size_t first, std::size_t last) noexcept {
        const DenormalFlushScope denormals(flush);
        const BlockResult done = node.process_partition(step.inputViews, step.outputViews, static_cast<Eigen::Index>(first), static_cast<Eigen::Index>(last));
        if (!done) {
            std::uint8_t none = 0;
            failure.compare_exchange_strong(none, result_code(done), std::memory_order_relaxed);
        }
    };
    late = !run_partitions(*m_runtime->pool, units, step.team, partition, m_runtime->deadline);
    const std::uint8_t code = failure.load(std::memory_order_relaxed);
    if (code != 0) {
        return std::unexpected(static_cast<EngineErrorCode>(code - 1));
    }
    return {};
}

//=============================================================================================================

void CompiledGraph::post_isolated(std::size_t k, Eigen::Index samples, std::uint64_t first) noexcept MNE_NONBLOCKING
{
    Step& step = m_steps[k];
    StepRuntime& rt = *step.rt;
    IsolatedRunner& runner = *step.isolated;
    if (runner.mailbox.load(std::memory_order_acquire) != kIdle) {
        rt.dropped.fetch_add(1, std::memory_order_relaxed);
        if (!rt.dropping) {
            rt.dropping = true;
            m_runtime->events->push({ExecutionEventKind::Dropped, static_cast<std::uint32_t>(k), m_runtime->blocks.load(std::memory_order_relaxed), 0});
        }
        return;
    }
    rt.dropping = false;
    for (std::size_t p = 0; p < step.inputs.size(); ++p) {
        const Buffer& buffer = m_buffers[static_cast<std::size_t>(step.inputs[p])];
        Eigen::MatrixXd& copy = runner.inputs[p];
        copy.leftCols(samples) = buffer.data.leftCols(samples);
        runner.inputViews[p] = BlockView(copy.data(), copy.rows(), samples, first, buffer.signal.sfreq);
    }
    for (std::size_t p = 0; p < step.outputs.size(); ++p) {
        const Buffer& buffer = m_buffers[static_cast<std::size_t>(step.outputs[p])];
        Eigen::MatrixXd& own = runner.outputs[p];
        runner.outputViews[p] = BlockWriteView(own.data(), own.rows(), samples, first, buffer.signal.sfreq);
    }
    runner.block = m_runtime->blocks.load(std::memory_order_relaxed);
    runner.flushDenormals = denormals_flushed();
    runner.mailbox.store(kPosted, std::memory_order_release);
    wake_isolated_node(runner.mailbox);
}

//=============================================================================================================

SourceNode& CompiledGraph::source() const noexcept
{
    return *m_source;
}

//=============================================================================================================

const StringList& CompiledGraph::source_ids() const noexcept
{
    return m_sourceIds;
}

//=============================================================================================================

bool CompiledGraph::same_sources(const CompiledGraph& other) const noexcept
{
    if (m_runtime->sourceCount != other.m_runtime->sourceCount) {
        return false;
    }
    for (std::size_t s = 0; s < m_runtime->sourceCount; ++s) {
        if (m_sources[s].node != other.m_sources[s].node) {
            return false;
        }
    }
    return true;
}

//=============================================================================================================

SourceStats CompiledGraph::source_stats(std::string_view id) const
{
    const auto it = std::ranges::find(m_sourceIds, id);
    if (it == m_sourceIds.end()) {
        return {};
    }
    const SourceState& state = m_sources[static_cast<std::size_t>(std::distance(m_sourceIds.begin(), it))];
    SourceStats stats;
    stats.blocks = state.blocks.load(std::memory_order_relaxed);
    stats.samples = state.total.load(std::memory_order_relaxed);
    stats.empty = state.empty.load(std::memory_order_relaxed);
    stats.discarded = state.discarded.load(std::memory_order_relaxed);
    stats.errors = state.errors.load(std::memory_order_relaxed);
    stats.exact = state.exact;
    return stats;
}

//=============================================================================================================

std::uint64_t CompiledGraph::lost_samples() const noexcept
{
    std::uint64_t lost = 0;
    for (std::size_t s = 0; s < m_runtime->sourceCount; ++s) {
        lost += m_sources[s].node->lost_samples();
    }
    return lost;
}

//=============================================================================================================

std::size_t CompiledGraph::index_of(std::string_view id) const
{
    return static_cast<std::size_t>(std::distance(m_order.begin(), std::ranges::find(m_order, id)));
}

//=============================================================================================================

std::shared_ptr<Node> CompiledGraph::node(std::string_view id) const
{
    const std::size_t k = index_of(id);
    return k < m_nodes.size() ? m_nodes[k] : nullptr;
}

//=============================================================================================================

const JSONObject& CompiledGraph::attributes(std::string_view id) const
{
    const std::size_t k = index_of(id);
    return k < m_attributes.size() ? m_attributes[k] : no_attributes();
}

//=============================================================================================================

std::string CompiledGraph::type(std::string_view id) const
{
    const std::size_t k = index_of(id);
    return k < m_types.size() ? m_types[k] : std::string();
}

//=============================================================================================================

NodePolicy CompiledGraph::policy(std::string_view id) const
{
    const std::size_t k = index_of(id);
    return k < m_nodes.size() ? m_steps[k].policy : NodePolicy{};
}

//=============================================================================================================

const StringList& CompiledGraph::order() const noexcept
{
    return m_order;
}

//=============================================================================================================

Eigen::Index CompiledGraph::block_size() const noexcept
{
    return m_blockSize;
}

//=============================================================================================================

bool CompiledGraph::allocation_free() const noexcept
{
    return m_allocationFree;
}

//=============================================================================================================

std::size_t CompiledGraph::lanes() const noexcept
{
    return m_runtime->lanes;
}

//=============================================================================================================

std::size_t CompiledGraph::team(std::string_view id) const
{
    const std::size_t k = index_of(id);
    return k < m_nodes.size() ? m_steps[k].team : 1;
}

//=============================================================================================================

int CompiledGraph::buffer_of(std::string_view id, std::string_view port) const
{
    const std::size_t k = index_of(id);
    if (k >= m_nodes.size()) {
        return -1;
    }
    const int p = port_index(m_nodes[k]->spec().outputs, port);
    return p < 0 ? -1 : m_steps[k].outputs[static_cast<std::size_t>(p)];
}

//=============================================================================================================

SignalInfo CompiledGraph::signal(std::string_view id, std::string_view port) const
{
    const int buffer = buffer_of(id, port);
    return buffer < 0 ? SignalInfo{} : m_buffers[static_cast<std::size_t>(buffer)].signal;
}

//=============================================================================================================

BlockView CompiledGraph::output(std::string_view id, std::string_view port) const
{
    const int buffer = buffer_of(id, port);
    if (buffer < 0) {
        return {};
    }
    const Buffer& b = m_buffers[static_cast<std::size_t>(buffer)];
    const SourceState& feed = m_sources[b.source];
    if (!feed.delivered) {
        return {};
    }
    return {b.data.data(), b.data.rows(), feed.lastSamples, feed.lastFirst, b.signal.sfreq};
}

//=============================================================================================================

std::uint64_t CompiledGraph::errors(std::string_view id) const
{
    const std::size_t k = index_of(id);
    return k < m_nodes.size() ? m_steps[k].rt->errors.load(std::memory_order_relaxed) : 0;
}

//=============================================================================================================

NodeStats CompiledGraph::node_stats(std::string_view id) const
{
    const std::size_t k = index_of(id);
    if (k >= m_nodes.size()) {
        return {};
    }
    const StepRuntime& rt = *m_steps[k].rt;
    NodeStats stats;
    stats.calls = rt.calls.load(std::memory_order_relaxed);
    stats.errors = rt.errors.load(std::memory_order_relaxed);
    stats.overruns = rt.overruns.load(std::memory_order_relaxed);
    stats.skipped = rt.skipped.load(std::memory_order_relaxed);
    stats.dropped = rt.dropped.load(std::memory_order_relaxed);
    stats.last = std::chrono::nanoseconds(rt.lastNs.load(std::memory_order_relaxed));
    stats.longest = std::chrono::nanoseconds(rt.longestNs.load(std::memory_order_relaxed));
    stats.total = std::chrono::nanoseconds(rt.totalNs.load(std::memory_order_relaxed));
    stats.state = rt.state.load(std::memory_order_acquire);
    if (m_runtime->timing) {
        std::lock_guard lock(m_runtime->timingMutex);
        stats.timing = m_runtime->nodeTimes[k].summary();
    }
    const Step& step = m_steps[k];
    const int degradation = m_runtime->degradation.load(std::memory_order_relaxed);
    if (stats.state == NodeState::Active && step.shedLevel > 0 && degradation > 0 &&
        step.shedLevel <= m_runtime->levels[static_cast<std::size_t>(degradation - 1)]) {
        stats.state = NodeState::Degraded;
    }
    return stats;
}

//=============================================================================================================

std::uint64_t CompiledGraph::blocks() const noexcept
{
    return m_runtime->blocks.load(std::memory_order_acquire);
}

//=============================================================================================================

int CompiledGraph::degrade() noexcept MNE_NONBLOCKING
{
    Runtime& runtime = *m_runtime;
    const int step = runtime.degradation.load(std::memory_order_relaxed);
    if (step >= static_cast<int>(runtime.levels.size())) {
        return step;
    }
    runtime.degradation.store(step + 1, std::memory_order_relaxed);
    runtime.events->push({ExecutionEventKind::Degraded, ExecutionEvent::kGraph, runtime.blocks.load(std::memory_order_relaxed), step + 1});
    return step + 1;
}

//=============================================================================================================

int CompiledGraph::recover() noexcept MNE_NONBLOCKING
{
    Runtime& runtime = *m_runtime;
    const int step = runtime.degradation.load(std::memory_order_relaxed);
    if (step == 0) {
        return 0;
    }
    runtime.degradation.store(step - 1, std::memory_order_relaxed);
    runtime.events->push({ExecutionEventKind::Recovered, ExecutionEvent::kGraph, runtime.blocks.load(std::memory_order_relaxed), step - 1});
    return step - 1;
}

//=============================================================================================================

int CompiledGraph::degradation() const noexcept
{
    return m_runtime->degradation.load(std::memory_order_relaxed);
}

//=============================================================================================================

int CompiledGraph::degradation_steps() const noexcept
{
    return static_cast<int>(m_runtime->levels.size());
}

//=============================================================================================================

std::size_t CompiledGraph::check_hangs(std::chrono::steady_clock::time_point now) noexcept
{
    const std::int64_t nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
    std::size_t found = 0;
    for (std::size_t k = 0; k < m_runtime->count; ++k) {
        Step& step = m_steps[k];
        StepRuntime& rt = *step.rt;
        const std::int64_t timeout = step.policy.hang_timeout.count();
        const std::int64_t started = rt.startedNs.load(std::memory_order_acquire);
        if (timeout <= 0 || started == 0 || nowNs - started <= timeout) {
            continue;
        }
        const std::uint64_t call = rt.calls.load(std::memory_order_acquire);
        if (rt.hangReported.exchange(call, std::memory_order_acq_rel) == call) {
            continue;
        }
        const std::uint64_t block = m_runtime->blocks.load(std::memory_order_relaxed);
        m_runtime->events->push({ExecutionEventKind::Hang, static_cast<std::uint32_t>(k), block, nowNs - started});
        apply_watchdog(rt, watchdog_state(step.policy, step.essential), *m_runtime->events, static_cast<std::uint32_t>(k), block);
        report_incident(k, ExecutionEventKind::IncidentDeadline);
        ++found;
    }
    return found;
}

//=============================================================================================================

bool CompiledGraph::watched() const noexcept
{
    return m_runtime->watched;
}

//=============================================================================================================

std::vector<ExecutionEvent> CompiledGraph::take_events()
{
    std::vector<ExecutionEvent> events;
    ExecutionEvent event;
    while (m_runtime->events->pop(event)) {
        events.push_back(event);
    }
    return events;
}

//=============================================================================================================

std::uint64_t CompiledGraph::lost_events() const noexcept
{
    return m_runtime->events->lost();
}

//=============================================================================================================

StringList CompiledGraph::person_outputs() const
{
    StringList ids;
    for (std::size_t k = 0; k < m_runtime->count; ++k) {
        if (m_steps[k].person != PersonOutput::None) {
            ids.push_back(m_order[k]);
        }
    }
    return ids;
}

//=============================================================================================================

bool CompiledGraph::in_incident(std::string_view id) const noexcept
{
    const std::size_t k = index_of(id);
    return k < m_runtime->count && m_steps[k].output && m_steps[k].incident.load(std::memory_order_acquire) != 0;
}

//=============================================================================================================

std::size_t CompiledGraph::resume_person_outputs() noexcept
{
    std::size_t resumed = 0;
    const std::uint64_t block = m_runtime->blocks.load(std::memory_order_relaxed);
    for (std::size_t k = 0; k < m_runtime->count; ++k) {
        Step& step = m_steps[k];
        if (step.output && step.incident.exchange(0, std::memory_order_acq_rel) != 0) {
            m_runtime->events->push({ExecutionEventKind::Resumed, static_cast<std::uint32_t>(k), block, static_cast<std::int64_t>(ResumeMode::Manual)});
            ++resumed;
        }
    }
    return resumed;
}

//=============================================================================================================

void CompiledGraph::inherit_incidents(const CompiledGraph& previous) noexcept MNE_NONBLOCKING
{
    for (std::size_t k = 0; k < m_runtime->count; ++k) {
        Step& step = m_steps[k];
        if (!step.output) {
            continue;
        }
        for (std::size_t j = 0; j < previous.m_runtime->count; ++j) {
            const std::uint64_t incident = previous.m_steps[j].incident.load(std::memory_order_acquire);
            if (previous.m_nodes[j] == m_nodes[k] && incident != 0) {
                // The cause keeps its kind; the node that caused it is the output here, as the old graph is gone
                std::uint64_t none = 0;
                step.incident.compare_exchange_strong(none, pack_incident(static_cast<ExecutionEventKind>(incident & 0xFFU), k), std::memory_order_acq_rel);
            }
        }
    }
}

//=============================================================================================================

const std::vector<StringList>& CompiledGraph::model_stimulation_paths() const noexcept
{
    return m_modelStimulationPaths;
}

//=============================================================================================================

bool CompiledGraph::timing() const noexcept
{
    return m_runtime->timing;
}

//=============================================================================================================

std::size_t CompiledGraph::collect_timing()
{
    Runtime& runtime = *m_runtime;
    if (!runtime.timing) {
        return 0;
    }
    std::lock_guard lock(runtime.timingMutex);
    const auto add = [&runtime](const TimingRecord& record) {
        const std::chrono::nanoseconds time(ticks_to_ns(record.end - record.start, runtime.nsPerTick));
        if (record.node == TimingRecord::kBlock) {
            runtime.blockTimes.record(time);
        } else if (record.node < runtime.nodeTimes.size()) {
            runtime.nodeTimes[record.node].record(time);
        }
    };
    std::size_t read = 0;
    for (const std::shared_ptr<TimingRing>& ring : runtime.timingRings) {
        read += ring->drain(add);
    }
    for (std::size_t k = 0; k < runtime.count; ++k) {
        if (const std::shared_ptr<IsolatedRunner>& runner = m_steps[k].isolated; runner && runner->timing) {
            read += runner->timing->drain(add);
        }
    }
    return read;
}

//=============================================================================================================

DurationSummary CompiledGraph::block_timing() const
{
    if (!m_runtime->timing) {
        return {};
    }
    std::lock_guard lock(m_runtime->timingMutex);
    return m_runtime->blockTimes.summary();
}

//=============================================================================================================

std::uint64_t CompiledGraph::lost_timings() const noexcept
{
    std::uint64_t lost = 0;
    for (const std::shared_ptr<TimingRing>& ring : m_runtime->timingRings) {
        lost += ring->lost();
    }
    for (std::size_t k = 0; k < m_runtime->count; ++k) {
        if (const std::shared_ptr<IsolatedRunner>& runner = m_steps[k].isolated; runner && runner->timing) {
            lost += runner->timing->lost();
        }
    }
    return lost;
}

//=============================================================================================================

std::vector<NodeParameterInfo> CompiledGraph::parameters(std::string_view id) const
{
    const std::size_t k = index_of(id);
    return k < m_nodes.size() ? m_nodes[k]->parameters() : std::vector<NodeParameterInfo>{};
}

//=============================================================================================================

EngineExpected<NodeParameterValue> CompiledGraph::parameter(std::string_view id, std::string_view parameter) const
{
    const std::size_t k = index_of(id);
    if (k >= m_nodes.size()) {
        return engine_error(EngineErrorCode::UnknownData, std::format("the graph has no node '{}'", id));
    }
    std::lock_guard lock(m_runtime->parameterMutex);
    auto value = m_nodes[k]->parameter(parameter);
    if (!value) {
        return engine_error(value.error().code, std::format("node '{}': {}", id, value.error().message));
    }
    return value;
}

//=============================================================================================================

EngineExpected<std::uint64_t> CompiledGraph::set_parameter(std::string_view id, std::string_view parameter, const NodeParameterValue& value, std::uint64_t at)
{
    const std::size_t k = index_of(id);
    if (k >= m_nodes.size()) {
        return engine_error(EngineErrorCode::UnknownData, std::format("the graph has no node '{}'", id));
    }
    const std::vector<NodeParameterInfo> infos = m_nodes[k]->parameters();
    const auto info = std::ranges::find(infos, parameter, &NodeParameterInfo::id);
    if (info == infos.end()) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("node '{}' has no parameter '{}'", id, parameter));
    }
    if (info->apply == ParameterApply::Restart) {
        return engine_error(EngineErrorCode::InvalidParameter,
                            std::format("{}/{} needs a restart of the node; BlockExecutor::set_parameter() applies it", id, parameter));
    }
    if (m_steps[k].policy.isolated) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("node '{}' is isolated; it changes only by a restart", id));
    }
    auto checked = check_parameter_value(*info, value);
    if (!checked) {
        return engine_error(checked.error().code, std::format("node '{}': {}", id, checked.error().message));
    }
    std::lock_guard lock(m_runtime->parameterMutex);
    if (m_runtime->pending.size() >= kParameterCapacity) {
        retire_committed();
        if (m_runtime->pending.size() >= kParameterCapacity) {
            return engine_error(EngineErrorCode::Busy, std::format("{} parameter changes wait for the graph; set {}/{} later", kParameterCapacity, id, parameter));
        }
    }
    auto staged = m_nodes[k]->stage_parameter(parameter, *checked);
    if (!staged) {
        return engine_error(staged.error().code, std::format("node '{}': {}", id, staged.error().message));
    }
    return post_parameter(k, parameter, *checked, std::move(*staged), at, false);
}

//=============================================================================================================

EngineExpected<std::uint64_t> CompiledGraph::post_parameter(std::size_t k, std::string_view parameter, const NodeParameterValue& value,
                                                            std::unique_ptr<ParameterChange> change, std::uint64_t at, bool restarted)
{
    // Called with the parameter mutex held and room in the mailbox (fewer than kParameterCapacity pending)
    Runtime& runtime = *m_runtime;
    const std::uint64_t ticket = g_parameterTickets.fetch_add(1, std::memory_order_relaxed) + 1;
    runtime.pending.emplace(ticket, ParameterPending{.node = k, .parameter = std::string(parameter), .value = value, .restarted = restarted});
    ParameterChange* posted = change.release(); // owned by the mailbox until it is retired
    if (!runtime.mailbox.push({.change = posted, .ticket = ticket, .at = at, .node = static_cast<std::uint32_t>(k)})) {
        const std::unique_ptr<ParameterChange> released(posted);
        runtime.pending.erase(ticket);
        return engine_error(EngineErrorCode::Busy, "the parameter mailbox is full");
    }
    const JSONValue json = parameter_to_json(value);
    m_changed[k].insert(parameter, json);
    m_attributes[k].insert(parameter, json);
    m_graph.replace(m_order[k], m_nodes[k], m_attributes[k]);
    return ticket;
}

//=============================================================================================================

void CompiledGraph::retire_committed()
{
    // Called with the parameter mutex held
    Runtime& runtime = *m_runtime;
    ParameterDone done;
    while (runtime.committed.peek(done)) {
        runtime.committed.pop();
        const std::unique_ptr<ParameterChange> released(done.change); // the rings carry the change as a raw pointer
        const auto it = runtime.pending.find(done.ticket);
        if (it == runtime.pending.end()) {
            continue;
        }
        runtime.reports.push_back({.ticket = done.ticket,
                                   .node = m_order[it->second.node],
                                   .parameter = it->second.parameter,
                                   .value = it->second.value,
                                   .sample = done.sample,
                                   .block = done.block,
                                   .restarted = it->second.restarted});
        runtime.pending.erase(it);
    }
}

//=============================================================================================================

std::vector<ParameterCommit> CompiledGraph::retire_parameters()
{
    std::lock_guard lock(m_runtime->parameterMutex);
    retire_committed();
    std::vector<ParameterCommit> reports = std::move(m_runtime->reports);
    m_runtime->reports.clear();
    return reports;
}

//=============================================================================================================

std::size_t CompiledGraph::pending_parameters() const
{
    std::lock_guard lock(m_runtime->parameterMutex);
    return m_runtime->pending.size();
}

//=============================================================================================================

void CompiledGraph::commit_parameters() noexcept MNE_NONBLOCKING
{
    const SourceState& reference = m_sources[0];
    commit_due_parameters(reference.delivered ? reference.lastFirst + static_cast<std::uint64_t>(std::max<Eigen::Index>(0, reference.lastSamples)) : 0, true);
}

//=============================================================================================================

void CompiledGraph::commit_due_parameters(std::uint64_t first, bool all) noexcept MNE_NONBLOCKING
{
    Runtime& runtime = *m_runtime;
    const std::uint64_t block = runtime.blocks.load(std::memory_order_relaxed);
    ParameterPost post;
    while (runtime.mailbox.peek(post)) {
        if (!all && post.at != kNow && post.at > first) {
            break; // changes take effect in order: a later one waits for this one
        }
        if (post.change != nullptr) {
            post.change->commit();
        }
        static_cast<void>(runtime.committed.push({.change = post.change, .ticket = post.ticket, .sample = first, .block = block}));
        static_cast<void>(runtime.events->push({ExecutionEventKind::ParameterCommitted, post.node, block, static_cast<std::int64_t>(first)}));
        runtime.mailbox.pop();
    }
}

//=============================================================================================================

EngineExpected<std::pair<std::shared_ptr<CompiledGraph>, std::uint64_t>> CompiledGraph::rebuild(std::string_view id, std::string_view parameter,
                                                                                                const NodeParameterValue& value,
                                                                                                const CompiledGraph* running) const
{
    const std::size_t k = index_of(id);
    if (k >= m_nodes.size()) {
        return engine_error(EngineErrorCode::UnknownData, std::format("the graph has no node '{}'", id));
    }
    const std::vector<NodeParameterInfo> infos = m_nodes[k]->parameters();
    const auto info = std::ranges::find(infos, parameter, &NodeParameterInfo::id);
    if (info == infos.end()) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("node '{}' has no parameter '{}'", id, parameter));
    }
    auto checked = check_parameter_value(*info, value);
    if (!checked) {
        return engine_error(checked.error().code, std::format("node '{}': {}", id, checked.error().message));
    }
    auto replacement = m_nodes[k]->replacement(parameter, *checked);
    if (!replacement) {
        return engine_error(replacement.error().code, std::format("node '{}': {}", id, replacement.error().message));
    }
    NodeGraph graph;
    JSONObject attributes;
    std::vector<JSONObject> changed;
    {
        std::lock_guard lock(m_runtime->parameterMutex);
        graph = m_graph;
        attributes = m_attributes[k];
        changed = m_changed;
    }
    attributes.insert(parameter, parameter_to_json(*checked));
    graph.replace(id, std::move(*replacement), attributes);
    // The restarted node observes what it observed, and its observers follow it
    if (auto bound = NodeRegistry::bind_observers(graph); !bound) {
        return engine_error(bound.error().code, std::format("restarting node '{}' for {}: {}", id, parameter, bound.error().message));
    }
    CompileOptions options = m_options;
    options.running = running;
    auto compiled = compile(graph, options);
    if (!compiled) {
        return engine_error(compiled.error().code, std::format("restarting node '{}' for {}: {}", id, parameter, compiled.error().message));
    }
    CompiledGraph& next = **compiled;
    for (std::size_t j = 0; j < m_order.size(); ++j) {
        const std::size_t to = next.index_of(m_order[j]);
        if (to < next.m_changed.size()) {
            next.m_changed[to] = changed[j];
        }
    }
    std::lock_guard lock(next.m_runtime->parameterMutex);
    auto ticket = next.post_parameter(next.index_of(id), parameter, *checked, nullptr, kNow, true);
    if (!ticket) {
        return std::unexpected(ticket.error());
    }
    return std::pair{std::move(*compiled), *ticket};
}

//=============================================================================================================

std::size_t CompiledGraph::store_parameters(ParameterTree& tree) const
{
    std::lock_guard lock(m_runtime->parameterMutex);
    std::size_t written = 0;
    for (std::size_t k = 0; k < m_changed.size(); ++k) {
        for (const std::string& key : m_changed[k].keys()) {
            tree.set_param(m_order[k] + "/" + key, m_changed[k][key]);
            ++written;
        }
    }
    return written;
}
