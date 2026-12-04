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
#include <cstdint>
#include <memory>
#include <mutex>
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
    std::chrono::nanoseconds timeout = std::chrono::seconds(1); /**< Longest wait for one block; a timeout is counted, the run goes on. */
    std::uint64_t max_blocks = 0;                               /**< Blocks after which run() returns; 0 runs to the end of the stream or stop(). */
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
    std::uint64_t blocks = 0;      /**< Blocks processed. */
    std::uint64_t samples = 0;     /**< Samples processed. */
    std::uint64_t next_sample = 0; /**< Index of the sample after the last one processed. */
    std::uint64_t gaps = 0;        /**< Blocks that did not start where the previous one ended. */
    std::uint64_t lost = 0;        /**< Samples the source lost (SourceNode::lost_samples()). */
    std::uint64_t errors = 0;      /**< Blocks in which a node failed. */
    std::uint64_t timeouts = 0;    /**< Waits for a block that timed out. */
    std::uint64_t swaps = 0;       /**< Graphs swapped in. */
};

//=============================================================================================================
/**
 * Runs a compiled graph on the calling thread: acquire a block from the source, process it, repeat. Another
 * thread may stop() the run or swap() in a new graph, compiled off the real-time path. The swap takes effect
 * between two blocks: the block after the last one of the old graph is the first one of the new graph. Both
 * graphs read from the same source node, so no sample is lost or repeated, and every node they share carries its
 * state over. Graphs that no longer run are released on the control path, never on the running thread.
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
     * Swaps in a new graph at the next block boundary; thread-safe, from the control path. If the previous swap
     * has not been taken yet, waits until it is.
     *
     * @param[in] next   The new graph; it reads from the same source node and has the same block length.
     *
     * @return Nothing, or InvalidGraph when @p next reads from another source or has another block length.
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

private:
    void collect();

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
};

} // namespace mne

#endif // ENGINE_BLOCK_EXECUTOR_H
