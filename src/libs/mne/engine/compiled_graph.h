//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     compiled_graph.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    NodeGraph, a graph of nodes built in code or from an MNA graph, and CompiledGraph, its fixed schedule.
 *
 * Compiling validates the graph (every input connected once, at least one source, no cycle, every node fed by one
 * source), orders it, prepares every node for its inputs and allocates one buffer per output port for the longest
 * block. Running a block is then a walk over the schedule: no allocation, no lock, no lookup.
 *
 * With a thread pool, nodes that do not depend on each other run at the same time on a fixed number of lanes,
 * scheduled by their dependencies with one barrier per block, and a node that declares partition_units() runs on
 * a team of threads with fixed partitions. Each node computes what it computes on one thread, so the results are
 * bit-identical to the sequential schedule. The thread that runs the graph takes part in the lanes and teams and
 * waits for the other threads by spinning with the CPU's pause instruction (ThreadPool::parallel_for_partitions()
 * with a deadline): it never sleeps or yields its core, however loaded the machine is; a node that returns after
 * the block's deadline puts the outputs to a person downstream in a deadline incident instead.
 *
 * Several sources: the reference source (the first one added, or CompileOptions::reference) forms the blocks;
 * every other source delivers, per block, its samples in the time span of the reference's block: exactly by their
 * clocks (map_range_exact() of mne_acq) when both are phase-locked in one clock domain, else nominally (samples 0
 * at the same instant, nominal rates). Blocks of different sources have different lengths, so every node reads
 * from the nodes of one source only.
 */

#ifndef ENGINE_COMPILED_GRAPH_H
#define ENGINE_COMPILED_GRAPH_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "engine_error.h"
#include "engine_global.h"
#include "execution_event.h"
#include "node.h"
#include "node_policy.h"
#include <mne/base/duration_histogram.h>
#include <mne/base/json.h>
#include <mne/base/realtime.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class CompiledGraph;
class ParameterTree;
class ThreadPool;

//=============================================================================================================
/**
 * Nodes by id and the connections between their ports. Building it checks nothing; CompiledGraph::compile() does.
 *
 * @brief A graph of nodes, built in code or by NodeRegistry::instantiate() from an MNA PipelineGraph.
 *
 * @snippet ex_engine/main.cpp engine_graph
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT NodeGraph
{
public:
    /** @brief A connection from an output port to an input port; an empty port name means the node's only port. */
    struct Edge
    {
        std::string from;   /**< Id of the node that writes. */
        std::string output; /**< Its output port. */
        std::string to;     /**< Id of the node that reads. */
        std::string input;  /**< Its input port. */
    };

    //=========================================================================================================
    /**
     * Adds a node.
     *
     * @param[in] id           Unique id of the node in this graph.
     * @param[in] node         The node; it may be shared with a running graph, whose state it then carries over.
     * @param[in] attributes   The attributes the node was created from, if it came from the NodeRegistry.
     * @param[in] type         The NodeRegistry type it was created as, if it came from the NodeRegistry.
     *
     * @return The graph, to chain further calls.
     */
    NodeGraph& add(std::string id, std::shared_ptr<Node> node, JSONObject attributes = {}, std::string type = {});

    //=========================================================================================================
    /**
     * Connects an output port of one node to an input port of another.
     *
     * @param[in] from     Id of the node that writes.
     * @param[in] output   Its output port; empty for its only output.
     * @param[in] to       Id of the node that reads.
     * @param[in] input    Its input port; empty for its only input.
     *
     * @return The graph, to chain further calls.
     */
    NodeGraph& connect(std::string_view from, std::string_view output, std::string_view to, std::string_view input);

    //=========================================================================================================
    /**
     * Connects the only output of one node to the only input of another.
     *
     * @param[in] from   Id of the node that writes.
     * @param[in] to     Id of the node that reads.
     *
     * @return The graph, to chain further calls.
     */
    NodeGraph& connect(std::string_view from, std::string_view to);

    /** @return The ids in the order the nodes were added. */
    [[nodiscard]] StringList ids() const;

    /** @param[in] id   A node id. @return The node, or nullptr if there is none. */
    [[nodiscard]] std::shared_ptr<Node> node(std::string_view id) const;

    /** @param[in] id   A node id. @return The attributes it was added with; empty if there is none. */
    [[nodiscard]] const JSONObject& attributes(std::string_view id) const;

    /** @param[in] id   A node id. @return The NodeRegistry type it was added with; empty if there is none. */
    [[nodiscard]] std::string type(std::string_view id) const;

    /** @return The connections in the order they were made. */
    [[nodiscard]] const std::vector<Edge>& edges() const;

    //=========================================================================================================
    /**
     * Sets how the executor treats a node: its degradation level, whether it is essential, its watchdog budget,
     * its hang timeout, whether it is isolated.
     *
     * @param[in] id       Id of a node of this graph; nothing happens if there is none.
     * @param[in] policy   The policy.
     *
     * @return The graph, to chain further calls.
     *
     * @since 3.0.0
     */
    NodeGraph& set_policy(std::string_view id, NodePolicy policy);

    /** @param[in] id   A node id. @return Its policy; the default if it has none or there is no such node. @since 3.0.0 */
    [[nodiscard]] NodePolicy policy(std::string_view id) const;

    //=========================================================================================================
    /**
     * Declares the clock of a source, e.g. when devices are wired to one clock; it replaces SourceNode::clock().
     *
     * @param[in] id      Id of a source of this graph; nothing happens if there is none.
     * @param[in] clock   The clock.
     *
     * @return The graph, to chain further calls.
     *
     * @since 3.0.0
     */
    NodeGraph& set_clock(std::string_view id, SourceClock clock);

    /** @param[in] id   A node id. @return The declared clock, or nullopt if none was declared. @since 3.0.0 */
    [[nodiscard]] std::optional<SourceClock> clock(std::string_view id) const;

    //=========================================================================================================
    /**
     * Replaces a node, keeping its connections, policy and clock; how a parameter that needs a restart is applied.
     *
     * @param[in] id           Id of a node of this graph; nothing happens if there is none.
     * @param[in] node         The new node.
     * @param[in] attributes   The attributes it stands for.
     *
     * @return The graph, to chain further calls.
     *
     * @since 3.0.0
     */
    NodeGraph& replace(std::string_view id, std::shared_ptr<Node> node, JSONObject attributes);

private:
    struct Entry
    {
        std::string id;
        std::shared_ptr<Node> node;
        JSONObject attributes;
        std::string type;
        NodePolicy policy{};
        std::optional<SourceClock> clock{};
    };

    std::vector<Entry> m_nodes;
    std::vector<Edge> m_edges;
};

//=============================================================================================================
/**
 * @brief How a graph is compiled.
 *
 * @snippet ex_engine/main.cpp engine_run
 *
 * @since 3.0.0
 */
struct CompileOptions
{
    Eigen::Index block_size = 100;          /**< Most samples per block of the reference source; every buffer is allocated for it. */
    const CompiledGraph* running = nullptr; /**< A graph that runs now: its nodes must not be prepared again. */
    std::shared_ptr<ThreadPool> pool{};     /**< Runs independent nodes at the same time and partitioned nodes on teams; null: everything on the calling thread. */
    std::size_t lanes = 0;                  /**< Most nodes at the same time; 0: as many as the graph has side by side, at most the pool's threads + 1; 1: in order. */
    std::size_t team_size = 0;              /**< Partitions of a node that declares partition_units(); 0: the pool's threads + 1; 1: no teams. */
    std::string reference{};                /**< Id of the source that forms the blocks; empty: the first source added. */
    SafetyPolicy safety{};                  /**< The application's safety policy, e.g. whether a model may drive stimulation. @since 3.0.0 */
    bool timing = false;                    /**< Time every node and every block on the cycle counter into per-thread rings, for collect_timing(). @since 3.0.0 */
    /**
     * The outputs read from outside the graph, each a node id and its port (empty: its only output), e.g. the outputs
     * of a setup. With them a node may leave an output that neither a node of the graph nor one of them reads
     * unwritten (Node::set_outputs_read()), and output() of such a port is not filled; nullopt: every output counts as
     * read. @since 3.0.0
     */
    std::optional<std::vector<std::pair<std::string, std::string>>> read_outputs{};
};

//=============================================================================================================
/**
 * @brief What a source delivered since its graph was compiled.
 *
 * @snippet ex_engine_setup/main.cpp engine_setup_run
 *
 * @since 3.0.0
 */
struct SourceStats
{
    std::uint64_t blocks = 0;    /**< Blocks in which it delivered samples. */
    std::uint64_t samples = 0;   /**< Samples it delivered. */
    std::uint64_t empty = 0;     /**< Blocks without samples of it: its span was empty, it timed out, failed or ended. */
    std::uint64_t discarded = 0; /**< Samples before the span of the first block, read and dropped. */
    std::uint64_t errors = 0;    /**< Waits for its samples that failed. */
    bool exact = false;          /**< Aligned to the reference by clock (map_range_exact()), not nominally. */
};

//=============================================================================================================
/**
 * A live parameter change that took effect, reported to the control side by CompiledGraph::retire_parameters().
 *
 * @brief One committed parameter change: which node and parameter, the value, and the sample it applies from.
 *
 * @snippet ex_engine_live/main.cpp engine_live_commits
 *
 * @since 3.0.0
 */
struct ParameterCommit
{
    std::uint64_t ticket = 0;   /**< What CompiledGraph::set_parameter() or BlockExecutor::set_parameter() returned. */
    std::string node{};         /**< Id of the node. */
    std::string parameter{};    /**< Id of the parameter. */
    NodeParameterValue value{}; /**< The value now in effect. */
    std::uint64_t sample = 0;   /**< First sample of the reference source it applies to. */
    std::uint64_t block = 0;    /**< Blocks the graph had processed when it took effect. */
    bool restarted = false;     /**< Applied by a replacement node in a rebuilt graph (ParameterApply::Restart). */
};

//=============================================================================================================
/**
 * A validated, ordered graph whose nodes are prepared and whose buffers are allocated: one buffer per output
 * port, as long as the longest block of its source. acquire() waits for the next block of the sources and
 * process() runs it through every node, in order or, with a thread pool, on lanes by their dependencies. A node
 * that fails a block has its outputs zeroed and its error counted; the other nodes go on.
 *
 * A node that is already prepared for the same inputs and block length (because it runs in another compiled
 * graph) is not prepared again, so it keeps its state: this is how BlockExecutor::swap() carries state over.
 * Preparing a node again while another graph runs it would race with its process(); with CompileOptions::running
 * set to that graph, compile() refuses instead.
 *
 * Degradation and watchdog (NodePolicy): degrade() and recover() step through the degradation levels of the nodes,
 * the BlockExecutor calls them when blocks exceed their budget; process() times every node with a budget and
 * bypasses or stops a node that overruns repeatedly; check_hangs(), on the control side, reports nodes that hang.
 * Everything is reported as an ExecutionEvent through a lock-free ring (take_events()).
 *
 * Safety (T14.6, D36): the engine provides mechanisms with safe defaults, the application owns its risk controls.
 * compile() finds every path from a model node (NodeSpec::model) to a stimulation output (PersonOutput::Stimulation)
 * and lists it (model_stimulation_paths()); it refuses the graph only if the application's SafetyPolicy says so.
 * Outputs to a person are essential: they and the nodes they read from are never degraded, and they are never
 * isolated. An output to a person is in an incident, from the same block on, when it or a node it reads from fails
 * a block, exceeds its budget, hangs, is bypassed or stopped by the watchdog, or is a model whose confidence output
 * falls below NodePolicy::confidence_threshold, or when a block would exceed the energy of its OutputLimit; samples
 * above the limit's amplitude are clamped. During an incident the output receives what its OutputSafety says for
 * the cause: zeros (the default), its last values held, its inputs, or what the application's SafetyHandler writes;
 * it leaves the incident on resume_person_outputs() (the default) or by itself in the first block without a cause.
 * Every incident, reaction, resume, run of clamped blocks and declared hold is reported as an ExecutionEvent.
 * Timing (CompileOptions::timing): every call of a node's process() and every block are timed on the cycle counter
 * (CycleClock); the thread that ran them writes their start and end into a lock-free ring of its own (one per lane,
 * one per isolated node), allocating nothing and taking no lock. The control side reads the rings with
 * collect_timing() into a DurationHistogram per node and one for the blocks: NodeStats::timing and block_timing()
 * give their p50, p99 and p99.9.
 *
 * @brief A graph compiled into a fixed schedule with preallocated buffers; runs one block per process().
 *
 * @snippet ex_engine/main.cpp engine_graph
 * @snippet ex_engine/main.cpp engine_safety
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT CompiledGraph
{
public:
    //=========================================================================================================
    /**
     * Validates, orders and prepares a graph and allocates its buffers, lanes, teams and isolated threads.
     *
     * @param[in] graph     The graph.
     * @param[in] options   Block length, thread pool, reference source.
     *
     * @return The compiled graph, or InvalidGraph (structure; a node fed by two sources; a source or essential
     *         node that would be degraded; an isolated node that is read from; a node of options.running that would
     *         have to be prepared again; a path from a model node to a stimulation output if options.safety refuses
     *         it, named in the message; an output to a person that is a source or isolated; a confidence port that is
     *         no output of a model), InvalidParameter (block length; a confidence threshold outside [0, 1] or of a node
     *         without a confidence port; an output limit that is negative, on a node that is no output to a person,
     *         or an energy cap without a window or sampling rate) or the error of a node's prepare(), with the node's
     *         id in the message.
     */
    [[nodiscard]] static EngineExpected<std::shared_ptr<CompiledGraph>> compile(const NodeGraph& graph, const CompileOptions& options = {});

    /** Stops the threads of isolated nodes; one that does not return within 200 ms is left to finish on its own. */
    ~CompiledGraph();
    CompiledGraph(const CompiledGraph&) = delete;
    CompiledGraph& operator=(const CompiledGraph&) = delete;

    //=========================================================================================================
    /**
     * Makes the next block ready: waits for the reference source's block (a stream) or reads it (a recording),
     * then lets every other source deliver its samples in the time span of that block.
     *
     * @param[in] timeout   Longest wait, per source.
     *
     * @return Nothing when a block of the reference source is ready, else its Timeout, EndOfStream or Source. Other
     *         sources without samples leave their nodes out of the block (SourceStats::empty).
     */
    BlockResult acquire(std::chrono::nanoseconds timeout) noexcept;

    //=========================================================================================================
    /**
     * Runs the block acquire() made ready through every node, in order or on lanes. Allocates nothing, and on a
     * pool the calling thread waits for the lanes and teams on other threads by spinning, never by sleeping.
     *
     * @param[in] budget   How long the block may take, e.g. the block period with a margin (RunOptions::block_budget);
     *                     a node that returns later, on any thread, is late, and the outputs to a person that read
     *                     from it are in a deadline incident (ExecutionEventKind::IncidentDeadline) from this block on,
     *                     as for a node over its own budget. 0 for no deadline.
     *
     * @return Nothing, or the code of the first node in order() that failed; every node ran.
     *
     * @since 3.0.0
     */
    BlockResult process(std::chrono::nanoseconds budget = std::chrono::nanoseconds::zero()) noexcept MNE_NONBLOCKING;

    /** @return The reference source. */
    [[nodiscard]] SourceNode& source() const noexcept;

    /** @return The ids of the sources, the reference source first. @since 3.0.0 */
    [[nodiscard]] const StringList& source_ids() const noexcept;

    /** @param[in] other   Another graph. @return Whether both read from the same source nodes with the same reference. @since 3.0.0 */
    [[nodiscard]] bool same_sources(const CompiledGraph& other) const noexcept;

    /** @param[in] id   A source id. @return What it delivered; empty if there is no such source. @since 3.0.0 */
    [[nodiscard]] SourceStats source_stats(std::string_view id) const;

    /** @return Samples all sources lost before the engine could take them (SourceNode::lost_samples()). @since 3.0.0 */
    [[nodiscard]] std::uint64_t lost_samples() const noexcept;

    /** @param[in] id   A node id. @return The node, or nullptr if there is none. */
    [[nodiscard]] std::shared_ptr<Node> node(std::string_view id) const;

    /** @param[in] id   A node id. @return The node as @p T, or nullptr if there is none or it is no @p T. */
    template<class T>
    [[nodiscard]] std::shared_ptr<T> node_as(std::string_view id) const
    {
        return std::dynamic_pointer_cast<T>(node(id));
    }

    /** @param[in] id   A node id. @return The attributes it was created from; empty if there is none. */
    [[nodiscard]] const JSONObject& attributes(std::string_view id) const;

    /** @param[in] id   A node id. @return The NodeRegistry type it was created as; empty if there is none. */
    [[nodiscard]] std::string type(std::string_view id) const;

    /** @param[in] id   A node id. @return Its policy; the default if there is no such node. @since 3.0.0 */
    [[nodiscard]] NodePolicy policy(std::string_view id) const;

    /** @return The node ids in the order they run without a pool: every node after the nodes it reads from. */
    [[nodiscard]] const StringList& order() const noexcept;

    /** @return Most samples per block of the reference source. */
    [[nodiscard]] Eigen::Index block_size() const noexcept;

    /** @return Whether the process() of every node allocates nothing (NodeSpec::allocation_free). */
    [[nodiscard]] bool allocation_free() const noexcept;

    /** @return Nodes that run at the same time at most; 1 when they run in order. @since 3.0.0 */
    [[nodiscard]] std::size_t lanes() const noexcept;

    /** @param[in] id   A node id. @return Partitions it runs in on a team; 1 when it runs on one thread. @since 3.0.0 */
    [[nodiscard]] std::size_t team(std::string_view id) const;

    //=========================================================================================================
    /**
     * @param[in] id     A node id.
     * @param[in] port   One of its output ports; empty for its only one.
     *
     * @return What flows through the port; empty if there is no such port.
     */
    [[nodiscard]] SignalInfo signal(std::string_view id, std::string_view port = {}) const;

    //=========================================================================================================
    /**
     * @param[in] id     A node id.
     * @param[in] port   One of its output ports; empty for its only one.
     *
     * @return The port's last block; empty if there is no such port or its source delivered no block yet. Read it
     *         while the graph does not run, or on the thread that runs it without a pool. A port that no node reads
     *         and CompileOptions::read_outputs does not name may be left unwritten by its node.
     */
    [[nodiscard]] BlockView output(std::string_view id, std::string_view port = {}) const;

    /** @param[in] id   A node id. @return Blocks the node failed. */
    [[nodiscard]] std::uint64_t errors(std::string_view id) const;

    /** @param[in] id   A node id. @return Its calls, errors, overruns and times, and how it runs now; thread-safe. @since 3.0.0 */
    [[nodiscard]] NodeStats node_stats(std::string_view id) const;

    /** @return Blocks processed. */
    [[nodiscard]] std::uint64_t blocks() const noexcept;

    //=========================================================================================================
    /**
     * Degrades the graph one step: the nodes of the next degradation level, and every node that reads from them,
     * are skipped or decimated from the next block on. Call it between blocks on the thread that runs the graph.
     *
     * @return The degradation step now; unchanged when every level is degraded already.
     *
     * @since 3.0.0
     */
    int degrade() noexcept MNE_NONBLOCKING;

    //=========================================================================================================
    /**
     * Takes back the last degradation step. Call it between blocks on the thread that runs the graph.
     *
     * @return The degradation step now; 0 when nothing is degraded.
     *
     * @since 3.0.0
     */
    int recover() noexcept MNE_NONBLOCKING;

    /** @return The degradation step: 0 for none, up to degradation_steps(). @since 3.0.0 */
    [[nodiscard]] int degradation() const noexcept;

    /** @return The distinct degradation levels of the nodes, the steps degrade() can take. @since 3.0.0 */
    [[nodiscard]] int degradation_steps() const noexcept;

    //=========================================================================================================
    /**
     * Control side: reports every node with a hang timeout that has been in process() for longer, once per call,
     * and bypasses or stops it as its policy says (it no longer runs once it returns). Thread-safe; the
     * BlockExecutor calls it from its watchdog thread.
     *
     * @param[in] now   The time to compare with.
     *
     * @return Hangs found by this call.
     *
     * @since 3.0.0
     */
    std::size_t check_hangs(std::chrono::steady_clock::time_point now) noexcept;

    /** @return Whether a node has a hang timeout, so check_hangs() needs to be called. @since 3.0.0 */
    [[nodiscard]] bool watched() const noexcept;

    /** @return The events since the last call, oldest first; one reader at a time. @since 3.0.0 */
    [[nodiscard]] std::vector<ExecutionEvent> take_events();

    /** @return Events lost because the ring was full. @since 3.0.0 */
    [[nodiscard]] std::uint64_t lost_events() const noexcept;

    /** @return The ids of the outputs to a person (NodeSpec::person_output), in the order of order(). @since 3.0.0 */
    [[nodiscard]] StringList person_outputs() const;

    //=========================================================================================================
    /**
     * @return For every model node and every stimulation output it reaches, directly or through other nodes, one
     *         shortest path as node ids from the model to the output; empty if no model reaches a stimulation output.
     *         For the application to show or audit; whether such a graph compiles is its SafetyPolicy.
     *
     * @since 3.0.0
     */
    [[nodiscard]] const std::vector<StringList>& model_stimulation_paths() const noexcept;

    /**
     * @param[in] id   A node id.
     *
     * @return Whether it is an output to a person in an incident now, receiving what its reaction gives; thread-safe.
     *
     * @since 3.0.0
     */
    [[nodiscard]] bool in_incident(std::string_view id) const noexcept;

    //=========================================================================================================
    /**
     * The explicit command that ends the incidents of the outputs to a person, so they receive their inputs again
     * from the next block on; outputs with ResumeMode::Manual (the default) resume in no other way. An output whose
     * cause persists (a model still below its threshold, a node still bypassed) is in an incident again in the next
     * block. Thread-safe; each output that resumes is reported as Resumed.
     *
     * @return Outputs resumed.
     *
     * @since 3.0.0
     */
    std::size_t resume_person_outputs() noexcept;

    //=========================================================================================================
    /**
     * Keeps the incidents of a graph this one replaces: every output to a person that both graphs share (the same
     * node) is in an incident of the same cause here if it is in @p previous. BlockExecutor calls it when it swaps
     * graphs, so a swap does not resume an output. Call it on the thread that runs the graphs, between blocks.
     *
     * @param[in] previous   The graph swapped out.
     *
     * @since 3.0.0
     */
    void inherit_incidents(const CompiledGraph& previous) noexcept MNE_NONBLOCKING;

    /** @return Whether the graph was compiled with CompileOptions::timing. @since 3.0.0 */
    [[nodiscard]] bool timing() const noexcept;

    //=========================================================================================================
    /**
     * Control side: reads the timing rings into the histograms of node_stats() and block_timing(). Call it often
     * enough that the rings (4096 records per thread) do not fill up; the BlockExecutor calls it from its watchdog
     * thread every RunOptions::watchdog_period and once at the end of a run. Thread-safe.
     *
     * @return Records read; 0 without CompileOptions::timing.
     *
     * @since 3.0.0
     */
    std::size_t collect_timing();

    //=========================================================================================================
    /**
     * @return The distribution of the time process() took per block, from the first node to the last, as of the
     *         last collect_timing(); empty without CompileOptions::timing. Thread-safe.
     *
     * @since 3.0.0
     */
    [[nodiscard]] DurationSummary block_timing() const;

    /** @return Timing records lost because a ring was full. @since 3.0.0 */
    [[nodiscard]] std::uint64_t lost_timings() const noexcept;

    /** A sample index for set_parameter()'s @p at: the next block boundary. @since 3.0.0 */
    static constexpr std::uint64_t kNow = ~std::uint64_t{0};

    /** Changes posted to a graph and not yet retired at most; set_parameter() reports Busy beyond. @since 3.0.0 */
    static constexpr std::size_t kParameterCapacity = 64;

    //=========================================================================================================
    /**
     * @param[in] id   A node id.
     *
     * @return The node's live parameters (Node::parameters()); empty if there is no such node or it has none.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<NodeParameterInfo> parameters(std::string_view id) const;

    //=========================================================================================================
    /**
     * Reads a parameter back on the control path: the value the node was created with or the last one set.
     *
     * @param[in] id          A node id.
     * @param[in] parameter   One of its parameters.
     *
     * @return The value, or UnknownData (no such node) or InvalidParameter (no such parameter).
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<NodeParameterValue> parameter(std::string_view id, std::string_view parameter) const;

    //=========================================================================================================
    /**
     * Changes a live parameter without blocking the real-time thread. On the calling thread the value is checked
     * and the node stages the change (Node::stage_parameter()); a preallocated lock-free mailbox carries it to the
     * thread that runs the graph, which commits it at the start of the first block whose first sample is at or after
     * @p at (kNow: the next block), so the change never takes effect before @p at; it is reported as a
     * ParameterCommitted event with the sample it applies from, and by retire_parameters(). Changes take effect in
     * the order they were set. The new value is recorded in the node's attributes, so a graph compiled against this
     * one (NodeRegistry::instantiate()) takes the node over, and store_parameters() saves it. Thread-safe on the
     * control path; never waits for the real-time thread.
     *
     * @param[in] id          A node id.
     * @param[in] parameter   One of its parameters; not ParameterApply::Restart (BlockExecutor::set_parameter()
     *                        applies those).
     * @param[in] value       The new value.
     * @param[in] at          The earliest sample of the reference source it may apply to; kNow for the next block.
     *
     * @return A ticket that identifies the change in retire_parameters(), or UnknownData (no such node),
     *         InvalidParameter (no such parameter, a value it rejects, a restart parameter, an isolated node) or Busy
     *         (kParameterCapacity changes are posted and not yet retired).
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::uint64_t> set_parameter(std::string_view id, std::string_view parameter, const NodeParameterValue& value,
                                                              std::uint64_t at = kNow);

    //=========================================================================================================
    /**
     * Retire phase, on the control path: takes the changes the real-time thread has committed, releases the state
     * they replaced and reports them. Call it now and then (BlockExecutor::retire_parameters() does it for every
     * graph it owns); set_parameter() calls it when the mailbox is full. Thread-safe.
     *
     * @return The changes committed since the last call, oldest first.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<ParameterCommit> retire_parameters();

    /** @return Changes set and not yet retired; thread-safe. @since 3.0.0 */
    [[nodiscard]] std::size_t pending_parameters() const;

    //=========================================================================================================
    /**
     * Commits every change in the mailbox now, whatever its @p at; the BlockExecutor calls it on the graph it swaps
     * out, at the block boundary of the swap, so no staged change is lost. Call it on the thread that runs the graph,
     * between blocks, or while the graph does not run.
     *
     * @since 3.0.0
     */
    void commit_parameters() noexcept MNE_NONBLOCKING;

    //=========================================================================================================
    /**
     * Applies a ParameterApply::Restart change: compiles, off the real-time path, a copy of this graph in which the
     * node is replaced by Node::replacement() and every other node is taken over with its state, with the options
     * this graph was compiled with; the new graph reports the change as committed in its first block. Swap it in
     * with BlockExecutor::swap() (BlockExecutor::set_parameter() does both).
     *
     * @param[in] id          A node id.
     * @param[in] parameter   One of its parameters.
     * @param[in] value       The new value.
     * @param[in] running     The graph that runs now, whose nodes must not be prepared again; nullptr if none runs.
     *
     * @return The new graph and the ticket of the change, or UnknownData, InvalidParameter, the error of
     *         Node::replacement() or why the rebuilt graph does not compile (e.g. a node downstream would have to be
     *         prepared again).
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::pair<std::shared_ptr<CompiledGraph>, std::uint64_t>> rebuild(std::string_view id, std::string_view parameter,
                                                                                                   const NodeParameterValue& value,
                                                                                                   const CompiledGraph* running) const;

    //=========================================================================================================
    /**
     * Saves every parameter changed live into a parameter tree as "<node id>/<parameter>", e.g. the tree of the
     * setup's graph, so the setup reloads with the values in effect now.
     *
     * @param[in, out] tree   The tree.
     *
     * @return Values written.
     *
     * @since 3.0.0
     */
    std::size_t store_parameters(ParameterTree& tree) const;

private:
    struct Step;
    struct Buffer;
    struct SourceState;
    struct Runtime;

    CompiledGraph();

    [[nodiscard]] std::size_t index_of(std::string_view id) const;
    [[nodiscard]] int buffer_of(std::string_view id, std::string_view port) const;
    void follow(std::size_t index, std::uint64_t first, std::uint64_t end, std::chrono::nanoseconds timeout) noexcept;
    void run_lane(std::size_t lane) noexcept MNE_NONBLOCKING;
    void run_step(std::size_t k, std::size_t lane) noexcept MNE_NONBLOCKING;
    [[nodiscard]] BlockResult run_team(std::size_t k, bool& late) noexcept MNE_NONBLOCKING;
    void post_isolated(std::size_t k, Eigen::Index samples, std::uint64_t first) noexcept MNE_NONBLOCKING;
    [[nodiscard]] bool degraded_now(std::size_t k) const noexcept MNE_NONBLOCKING;
    void report_incident(std::size_t k, ExecutionEventKind cause) noexcept MNE_NONBLOCKING;
    void raise_incident(std::size_t output, ExecutionEventKind cause, std::size_t node) noexcept MNE_NONBLOCKING;
    [[nodiscard]] bool confidence_low(std::size_t k, Eigen::Index samples) const noexcept MNE_NONBLOCKING;
    void deliver_to_person(std::size_t k, Eigen::Index samples, std::uint64_t first) noexcept MNE_NONBLOCKING;
    void commit_due_parameters(std::uint64_t first, bool all) noexcept MNE_NONBLOCKING;
    void retire_committed();
    [[nodiscard]] EngineExpected<std::uint64_t> post_parameter(std::size_t k, std::string_view parameter, const NodeParameterValue& value,
                                                               std::unique_ptr<ParameterChange> change, std::uint64_t at, bool restarted);

    StringList m_order;                              /**< Node ids in the order they run without a pool. */
    std::vector<std::shared_ptr<Node>> m_nodes;      /**< Nodes in that order. */
    std::vector<JSONObject> m_attributes;            /**< Their attributes. */
    StringList m_types;                              /**< Their NodeRegistry types. */
    StringList m_sourceIds;                          /**< Ids of the sources, the reference first. */
    std::unique_ptr<Step[]> m_steps;                 /**< Per node: buffers, views, dependencies, policy, run-time state. */
    std::vector<Buffer> m_buffers;                   /**< One per output port. */
    std::unique_ptr<SourceState[]> m_sources;        /**< Per source, the reference first. */
    std::unique_ptr<Runtime> m_runtime;              /**< Pool, lanes, degradation, events, counters. */
    std::shared_ptr<SourceNode> m_source;            /**< The reference source. */
    Eigen::Index m_blockSize = 0;                    /**< Most samples per block of the reference source. */
    bool m_allocationFree = true;                    /**< Every node allocates nothing per block. */
    std::vector<StringList> m_modelStimulationPaths; /**< One path per model and stimulation output it reaches. */
    SafetyPolicy m_safety;                           /**< The application's safety policy, with its handler. */
    NodeGraph m_graph;                               /**< The graph it was compiled from, for rebuild(). */
    CompileOptions m_options;                        /**< The options it was compiled with, without CompileOptions::running. */
    std::vector<JSONObject> m_changed;               /**< Per node, the parameters changed live, as attributes. */
};

} // namespace mne

#endif // ENGINE_COMPILED_GRAPH_H
