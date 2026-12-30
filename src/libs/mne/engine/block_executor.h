//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     block_executor.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    BlockExecutor: runs a compiled graph block by block on one thread and swaps graphs between blocks.
 *
 * Offline and real time differ only in the source: a recording is read as fast as the nodes run, an acquisition
 * stream paces the loop. The nodes, the blocks and so the results are the same.
 *
 * Overload: with a block budget, the executor times process() of every block; after overload_blocks blocks over
 * the budget in a row it degrades the graph one step (CompiledGraph::degrade()), after recovery_blocks blocks
 * under half the budget it recovers one step. The budget is also the deadline of each block: a node that returns
 * after it puts the outputs to a person downstream in a deadline incident (CompiledGraph::process()). A watchdog
 * thread on the control side reports nodes that hang (CompiledGraph::check_hangs()). For a graph compiled with
 * CompileOptions::timing, the same thread reads the timing rings (CompiledGraph::collect_timing()) every watchdog
 * period, and run() reads them once more at its end, so CompiledGraph::node_stats() and
 * CompiledGraph::block_timing() give the percentiles of the run.
 */

#ifndef ENGINE_BLOCK_EXECUTOR_H
#define ENGINE_BLOCK_EXECUTOR_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "compiled_graph.h"
#include "engine_error.h"
#include "engine_global.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string_view>
#include <thread>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief How long BlockExecutor::run() runs and waits.
 *
 * @snippet ex_engine/main.cpp engine_run
 *
 * @since 3.0.0
 */
struct RunOptions
{
    std::chrono::nanoseconds timeout = std::chrono::seconds(1);                  /**< Longest wait for one block; a timeout is counted, the run goes on. */
    std::uint64_t max_blocks = 0;                                                /**< Blocks after which run() returns; 0 runs to the end of the stream or stop(). */
    std::chrono::nanoseconds block_budget{0};                                    /**< Longest process() of a block, e.g. the block period with a margin, and the block's deadline (CompiledGraph::process()); 0: no degradation, no deadline. */
    std::uint32_t overload_blocks = 3;                                           /**< Blocks over the budget in a row that degrade the graph one step. */
    std::uint32_t recovery_blocks = 100;                                         /**< Blocks under half the budget in a row that recover one step. */
    std::chrono::microseconds watchdog_period = std::chrono::microseconds(1000); /**< How often the watchdog looks for hanging nodes, if a node has a hang timeout, and reads the timing rings, if the graph has timing. */
    bool flush_denormals = true;                                                 /**< Flush denormals to zero on the running thread and the pool's threads (DenormalFlushScope); false keeps the thread's mode. @since 3.0.0 */
};

//=============================================================================================================
/**
 * @brief Counters of a BlockExecutor since its construction.
 *
 * @snippet ex_engine/main.cpp engine_run
 *
 * @since 3.0.0
 */
struct RunStats
{
    std::uint64_t blocks = 0;       /**< Blocks processed. */
    std::uint64_t samples = 0;      /**< Samples of the reference source processed. */
    std::uint64_t next_sample = 0;  /**< Index of the sample after the last one processed, of the reference source. */
    std::uint64_t gaps = 0;         /**< Blocks of the reference source that did not start where the previous one ended. */
    std::uint64_t lost = 0;         /**< Samples the sources lost (SourceNode::lost_samples()). */
    std::uint64_t errors = 0;       /**< Blocks in which a node failed. */
    std::uint64_t timeouts = 0;     /**< Waits for a block that timed out. */
    std::uint64_t swaps = 0;        /**< Graphs swapped in. */
    std::uint64_t overloads = 0;    /**< Blocks whose process() exceeded the block budget. */
    std::uint64_t degradations = 0; /**< Degradation steps taken. */
    std::uint64_t recoveries = 0;   /**< Degradation steps taken back. */
    int degradation = 0;            /**< Degradation step of the graph that runs now. */
};

//=============================================================================================================
/**
 * Runs a compiled graph on the calling thread: acquire a block from the sources, process it, repeat; with a
 * thread pool in the graph, the calling thread and the pool's workers process it together. Another thread may
 * stop() the run or swap() in a new graph, compiled off the real-time path. The swap takes effect between two
 * blocks: the block after the last one of the old graph is the first one of the new graph. Both graphs read from
 * the same source nodes with the same reference, so no sample is lost or repeated, and every node they share
 * carries its state over; an output to a person they share stays in its incident (CompiledGraph::inherit_incidents()).
 * Graphs that no longer run are released on the control path, never on the running thread.
 *
 * @brief Runs a compiled graph block by block, offline or in real time, and swaps graphs between blocks.
 *
 * @snippet ex_engine/main.cpp engine_run
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT BlockExecutor
{
public:
    //=========================================================================================================
    /**
     * @param[in] graph   The graph to run; not null.
     */
    explicit BlockExecutor(std::shared_ptr<CompiledGraph> graph);

    ~BlockExecutor();
    BlockExecutor(const BlockExecutor&) = delete;
    BlockExecutor& operator=(const BlockExecutor&) = delete;

    //=========================================================================================================
    /**
     * Runs blocks on the calling thread until the source ends, stop() is called or @p options.max_blocks blocks
     * ran. One run at a time.
     *
     * @param[in] options   Wait per block, number of blocks.
     *
     * @return The counters, or InvalidGraph (already running) or the source's error (Source).
     */
    EngineExpected<RunStats> run(const RunOptions& options = {});

    //=========================================================================================================
    /**
     * Run with cancellation scoped to this invocation. A stop requested before the worker enters run()
     * prevents acquisition of the first block. A later request acts like stop() at a block boundary.
     *
     * @param[in] options   Wait per block, number of blocks.
     * @param[in] token     Cancellation token of the worker starting this run.
     *
     * @return The counters or the same error as run(options).
     * @since 3.0.0
     */
    EngineExpected<RunStats> run(const RunOptions& options, std::stop_token token);

    //=========================================================================================================
    /**
     * Swaps in a new graph at the next block boundary; thread-safe, from the control path. If the previous swap
     * has not been taken yet, waits until it is.
     *
     * @param[in] next   The new graph; it reads from the same source nodes, with the same reference, and has the
     *                    same block length.
     *
     * @return Nothing, or InvalidGraph when @p next reads from other sources or has another block length.
     */
    EngineExpected<void> swap(std::shared_ptr<CompiledGraph> next);

    /** Ends run() after the current block; thread-safe. */
    void stop() noexcept;

    /** @return Whether run() is running. */
    [[nodiscard]] bool running() const noexcept;

    /** @return The graph that runs now, or ran last. */
    [[nodiscard]] std::shared_ptr<CompiledGraph> graph() const;

    /** @return The counters; thread-safe. */
    [[nodiscard]] RunStats stats() const noexcept;

    //=========================================================================================================
    /**
     * Takes the events of the graphs (CompiledGraph::take_events()), including those of graphs that were swapped
     * out; thread-safe, from the control path.
     *
     * @return The events since the last call, per graph oldest first.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<ExecutionEvent> take_events();

    //=========================================================================================================
    /**
     * Changes a live parameter of a node of the graph that runs (or, after a swap() not yet taken, of the graph
     * swapped in) without blocking the running thread; thread-safe, from the control path. A ParameterApply::Restart
     * parameter is applied by a rebuilt graph (CompiledGraph::rebuild()) swapped in at the next block boundary, every
     * other one through the graph's mailbox (CompiledGraph::set_parameter()). Either way it is reported by
     * retire_parameters() with the sample it took effect at.
     *
     * @param[in] id          A node id.
     * @param[in] parameter   One of its parameters.
     * @param[in] value       The new value.
     * @param[in] at          The earliest sample it may apply to; CompiledGraph::kNow for the next block. A restart
     *                        takes effect at the next block boundary.
     *
     * @return The ticket of the change, or the error of CompiledGraph::set_parameter(), CompiledGraph::rebuild() or
     *         swap().
     *
     * @since 3.0.0
     */
    EngineExpected<std::uint64_t> set_parameter(std::string_view id, std::string_view parameter, const NodeParameterValue& value,
                                                std::uint64_t at = CompiledGraph::kNow);

    //=========================================================================================================
    /**
     * Reads a parameter back from the latest graph (the one swapped in, or the one that runs).
     *
     * @param[in] id          A node id.
     * @param[in] parameter   One of its parameters.
     *
     * @return The value, or the error of CompiledGraph::parameter().
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<NodeParameterValue> parameter(std::string_view id, std::string_view parameter) const;

    //=========================================================================================================
    /**
     * Retires the committed parameter changes of every graph, including those swapped out, and releases the state
     * they replaced; thread-safe, from the control path.
     *
     * @return The changes that took effect since the last call.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<ParameterCommit> retire_parameters();

private:
    void collect();
    void start_watchdog();
    void stop_watchdog();

    mutable std::mutex m_control;                        /**< Serialises the control path. */
    std::vector<std::shared_ptr<CompiledGraph>> m_owned; /**< Graphs alive: the active one, a pending one, retired ones. */
    std::atomic<CompiledGraph*> m_active{nullptr};       /**< Written by the running thread at a swap. */
    std::atomic<CompiledGraph*> m_pending{nullptr};      /**< Set by swap(), cleared by the running thread. */
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_stop{false};

    std::atomic<std::uint64_t> m_blocks{0};
    std::atomic<std::uint64_t> m_samples{0};
    std::atomic<std::uint64_t> m_nextSample{0};
    std::atomic<std::uint64_t> m_gaps{0};
    std::atomic<std::uint64_t> m_lost{0};
    std::atomic<std::uint64_t> m_errors{0};
    std::atomic<std::uint64_t> m_timeouts{0};
    std::atomic<std::uint64_t> m_swaps{0};
    std::atomic<std::uint64_t> m_overloads{0};
    std::atomic<std::uint64_t> m_degradations{0};
    std::atomic<std::uint64_t> m_recoveries{0};
    std::atomic<int> m_degradation{0};

    std::vector<ExecutionEvent> m_retiredEvents;   /**< Events of graphs released by collect(). */
    std::vector<ParameterCommit> m_retiredCommits; /**< Parameter changes of graphs released by collect(). */
    std::mutex m_watchMutex;                       /**< Guards the watchdog thread and its wake-up. */
    std::condition_variable m_watchWake;           /**< Wakes the watchdog to stop. */
    std::thread m_watchdog;                        /**< Calls check_hangs() and collect_timing() while a watched or timed graph runs. */
    bool m_watchStop = false;                      /**< Tells the watchdog to end. */
    std::chrono::microseconds m_watchPeriod{1000}; /**< Its period, from the RunOptions of the run. */
};

} // namespace mne

#endif // ENGINE_BLOCK_EXECUTOR_H
