//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     block_executor.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    BlockExecutor definitions.
 *
 * The swap is a hand-over through two atomic pointers. swap() stores the new graph in m_pending only when it is
 * empty; the running thread, between two blocks, publishes it as m_active and only then clears m_pending. The
 * control path frees a graph only when it is neither pending nor active, reading m_pending before m_active: if it
 * sees m_pending cleared, it also sees the graph that replaced the old one as active. So the running thread never
 * frees memory and the control path never frees a graph that runs.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "block_executor.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <format>
#include <thread>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

BlockExecutor::BlockExecutor(std::shared_ptr<CompiledGraph> graph)
{
    m_active.store(graph.get(), std::memory_order_release);
    m_owned.push_back(std::move(graph));
}

//=============================================================================================================

BlockExecutor::~BlockExecutor() = default;

//=============================================================================================================

EngineExpected<RunStats> BlockExecutor::run(const RunOptions& options)
{
    {
        std::lock_guard lock(m_control);
        if (m_active.load(std::memory_order_acquire) == nullptr) {
            return engine_error(EngineErrorCode::InvalidGraph, "there is no graph to run");
        }
        if (m_running.exchange(true)) {
            return engine_error(EngineErrorCode::InvalidGraph, "the executor runs already");
        }
        m_stop.store(false, std::memory_order_relaxed);
    }

    CompiledGraph* graph = m_active.load(std::memory_order_acquire);
    std::uint64_t ran = 0;
    EngineErrorCode failure = EngineErrorCode::Failed;
    bool failed = false;
    while (!m_stop.load(std::memory_order_relaxed) && (options.max_blocks == 0 || ran < options.max_blocks)) {
        // Block boundary: the new graph is published before m_pending is cleared (see the file comment)
        if (CompiledGraph* next = m_pending.load(std::memory_order_acquire)) {
            m_active.store(next, std::memory_order_release);
            m_pending.store(nullptr, std::memory_order_release);
            graph = next;
            m_swaps.fetch_add(1, std::memory_order_relaxed);
        }
        const BlockResult ready = graph->acquire(options.timeout);
        if (!ready) {
            if (ready.error() == EngineErrorCode::Timeout) {
                m_timeouts.fetch_add(1, std::memory_order_relaxed);
                continue;
            }
            if (ready.error() != EngineErrorCode::EndOfStream) {
                failure = ready.error();
                failed = true;
            }
            break;
        }
        const SourceNode& source = graph->source();
        const std::uint64_t first = source.acquired_first_sample();
        const auto samples = static_cast<std::uint64_t>(std::max<Eigen::Index>(source.acquired_samples(), 0));
        if (m_blocks.load(std::memory_order_relaxed) > 0 && first != m_nextSample.load(std::memory_order_relaxed)) {
            m_gaps.fetch_add(1, std::memory_order_relaxed);
        }
        if (!graph->process()) {
            m_errors.fetch_add(1, std::memory_order_relaxed);
        }
        m_lost.store(source.lost_samples(), std::memory_order_relaxed);
        m_samples.fetch_add(samples, std::memory_order_relaxed);
        m_nextSample.store(first + samples, std::memory_order_relaxed);
        m_blocks.fetch_add(1, std::memory_order_release);
        ++ran;
    }

    {
        // A swap that came after the last block takes effect now, so the next run starts with it
        std::lock_guard lock(m_control);
        if (CompiledGraph* next = m_pending.load(std::memory_order_acquire)) {
            m_active.store(next, std::memory_order_release);
            m_pending.store(nullptr, std::memory_order_release);
            m_swaps.fetch_add(1, std::memory_order_relaxed);
        }
        m_running.store(false, std::memory_order_release);
        collect();
    }
    if (failed) {
        return engine_error(failure, std::format("the source of the graph failed: {}", to_string(failure)));
    }
    return stats();
}

//=============================================================================================================

EngineExpected<void> BlockExecutor::swap(std::shared_ptr<CompiledGraph> next)
{
    if (!next) {
        return engine_error(EngineErrorCode::InvalidGraph, "a swapped-in graph must not be null");
    }
    while (true) {
        {
            std::lock_guard lock(m_control);
            CompiledGraph* pending = m_pending.load(std::memory_order_acquire);
            CompiledGraph* latest = pending ? pending : m_active.load(std::memory_order_acquire);
            if (latest && (&latest->source() != &next->source() || latest->block_size() != next->block_size())) {
                return engine_error(EngineErrorCode::InvalidGraph, "a swapped-in graph must read from the same source node with the same block size, "
                                                                   "or samples would be lost");
            }
            if (!m_running.load(std::memory_order_acquire)) {
                m_active.store(next.get(), std::memory_order_release);
                m_owned.push_back(std::move(next));
                m_swaps.fetch_add(1, std::memory_order_relaxed);
                collect();
                return {};
            }
            if (pending == nullptr) {
                CompiledGraph* raw = next.get();
                m_owned.push_back(std::move(next));
                m_pending.store(raw, std::memory_order_release);
                collect();
                return {};
            }
        }
        // The previous swap waits for the next block boundary
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
}

//=============================================================================================================

void BlockExecutor::stop() noexcept
{
    m_stop.store(true, std::memory_order_relaxed);
}

//=============================================================================================================

bool BlockExecutor::running() const noexcept
{
    return m_running.load(std::memory_order_acquire);
}

//=============================================================================================================

std::shared_ptr<CompiledGraph> BlockExecutor::graph() const
{
    std::lock_guard lock(m_control);
    const CompiledGraph* active = m_active.load(std::memory_order_acquire);
    const auto it = std::ranges::find_if(m_owned, [active](const auto& owned) { return owned.get() == active; });
    return it == m_owned.end() ? nullptr : *it;
}

//=============================================================================================================

RunStats BlockExecutor::stats() const noexcept
{
    RunStats s;
    s.blocks = m_blocks.load(std::memory_order_acquire);
    s.samples = m_samples.load(std::memory_order_relaxed);
    s.next_sample = m_nextSample.load(std::memory_order_relaxed);
    s.gaps = m_gaps.load(std::memory_order_relaxed);
    s.lost = m_lost.load(std::memory_order_relaxed);
    s.errors = m_errors.load(std::memory_order_relaxed);
    s.timeouts = m_timeouts.load(std::memory_order_relaxed);
    s.swaps = m_swaps.load(std::memory_order_relaxed);
    return s;
}

//=============================================================================================================

void BlockExecutor::collect()
{
    // m_pending before m_active: see the file comment
    const CompiledGraph* pending = m_pending.load(std::memory_order_acquire);
    const CompiledGraph* active = m_active.load(std::memory_order_acquire);
    std::erase_if(m_owned, [pending, active](const std::shared_ptr<CompiledGraph>& owned) {
        return owned.get() != pending && owned.get() != active;
    });
}
