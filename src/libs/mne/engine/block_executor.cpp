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
 *
 * The watchdog thread runs while run() runs and a graph it may run is watched (a node has a hang timeout). It
 * takes the control mutex for each look, so it never sees a graph that collect() frees; run() stops it after it
 * has cleared m_running under that mutex, so swap() cannot start a new one behind it.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "block_executor.h"

#include <mne/base/cycle_clock.h>
#include <mne/base/denormal_flush.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <format>
#include <iterator>
#include <optional>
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

BlockExecutor::~BlockExecutor()
{
    stop_watchdog();
}

//=============================================================================================================

EngineExpected<RunStats> BlockExecutor::run(const RunOptions& options)
{
    return run(options, {});
}

//=============================================================================================================

EngineExpected<RunStats> BlockExecutor::run(const RunOptions& options, std::stop_token token)
{
    const auto cancel = [this] {
        stop();
    };
    std::optional<std::stop_callback<decltype(cancel)>> cancellation;
    {
        std::lock_guard lock(m_control);
        if (m_active.load(std::memory_order_acquire) == nullptr) {
            return engine_error(EngineErrorCode::InvalidGraph, "there is no graph to run");
        }
        if (m_running.load(std::memory_order_relaxed)) {
            return engine_error(EngineErrorCode::InvalidGraph, "the executor runs already");
        }
        m_stop.store(false, std::memory_order_relaxed);
        // Register after clearing the previous stop, before publishing running() to control threads.
        cancellation.emplace(std::move(token), cancel);
        m_running.store(true, std::memory_order_release);
        m_watchPeriod = options.watchdog_period;
        start_watchdog();
    }

    // Denormals are flushed to zero on this thread for the run, and the graph runs its pool threads in the same mode
    const DenormalFlushScope denormals(options.flush_denormals || denormals_flushed());
    CompiledGraph* graph = m_active.load(std::memory_order_acquire);
    m_degradation.store(graph->degradation(), std::memory_order_relaxed);
    std::uint64_t ran = 0;
    EngineErrorCode failure = EngineErrorCode::Failed;
    bool failed = false;
    const std::int64_t budget = options.block_budget.count();
    const double nsPerTick = CycleClock::ns_per_tick();
    std::uint32_t over = 0;  // blocks over the budget in a row
    std::uint32_t under = 0; // blocks under half the budget in a row
    while (!m_stop.load(std::memory_order_relaxed) && (options.max_blocks == 0 || ran < options.max_blocks)) {
        // Block boundary: the new graph is published before m_pending is cleared (see the file comment)
        if (CompiledGraph* next = m_pending.load(std::memory_order_acquire)) {
            graph->commit_parameters(); // no staged change is lost with the graph swapped out
            next->inherit_incidents(*graph);
            m_active.store(next, std::memory_order_release);
            m_pending.store(nullptr, std::memory_order_release);
            graph = next;
            m_swaps.fetch_add(1, std::memory_order_relaxed);
            m_degradation.store(graph->degradation(), std::memory_order_relaxed);
            over = 0;
            under = 0;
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
        const std::uint64_t start = budget > 0 ? CycleClock::now() : 0;
        if (!graph->process(options.block_budget)) {
            m_errors.fetch_add(1, std::memory_order_relaxed);
        }
        if (budget > 0) {
            // Degradation order: overload sheds the lowest levels first, a quiet stretch brings them back
            const auto spent = static_cast<std::int64_t>(static_cast<double>(CycleClock::now() - start) * nsPerTick);
            if (spent > budget) {
                m_overloads.fetch_add(1, std::memory_order_relaxed);
                under = 0;
                if (++over >= options.overload_blocks) {
                    over = 0;
                    if (graph->degradation() < graph->degradation_steps()) {
                        m_degradation.store(graph->degrade(), std::memory_order_relaxed);
                        m_degradations.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            } else {
                over = 0;
                if (graph->degradation() > 0 && 2 * spent < budget) {
                    if (++under >= options.recovery_blocks) {
                        under = 0;
                        m_degradation.store(graph->recover(), std::memory_order_relaxed);
                        m_recoveries.fetch_add(1, std::memory_order_relaxed);
                    }
                } else {
                    under = 0;
                }
            }
        }
        m_lost.store(graph->lost_samples(), std::memory_order_relaxed);
        m_samples.fetch_add(samples, std::memory_order_relaxed);
        m_nextSample.store(first + samples, std::memory_order_relaxed);
        m_blocks.fetch_add(1, std::memory_order_release);
        ++ran;
    }

    cancellation.reset();
    {
        // A swap that came after the last block takes effect now, so the next run starts with it
        std::lock_guard lock(m_control);
        if (CompiledGraph* next = m_pending.load(std::memory_order_acquire)) {
            graph->commit_parameters();
            next->inherit_incidents(*graph);
            m_active.store(next, std::memory_order_release);
            m_pending.store(nullptr, std::memory_order_release);
            m_swaps.fetch_add(1, std::memory_order_relaxed);
        }
        m_running.store(false, std::memory_order_release);
        for (const std::shared_ptr<CompiledGraph>& owned : m_owned) {
            static_cast<void>(owned->collect_timing());
        }
        collect();
    }
    stop_watchdog();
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
            if (latest && (!latest->same_sources(*next) || latest->block_size() != next->block_size())) {
                return engine_error(EngineErrorCode::InvalidGraph, "a swapped-in graph must read from the same source nodes, with the same reference "
                                                                   "and block size, or samples would be lost");
            }
            if (!m_running.load(std::memory_order_acquire)) {
                if (CompiledGraph* active = m_active.load(std::memory_order_acquire)) {
                    active->commit_parameters(); // nothing runs it: its staged changes take effect now
                    next->inherit_incidents(*active);
                }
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
                start_watchdog();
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
    s.overloads = m_overloads.load(std::memory_order_relaxed);
    s.degradations = m_degradations.load(std::memory_order_relaxed);
    s.recoveries = m_recoveries.load(std::memory_order_relaxed);
    s.degradation = m_degradation.load(std::memory_order_relaxed);
    return s;
}

//=============================================================================================================

std::vector<ExecutionEvent> BlockExecutor::take_events()
{
    std::lock_guard lock(m_control);
    std::vector<ExecutionEvent> events = std::move(m_retiredEvents);
    m_retiredEvents.clear();
    for (const std::shared_ptr<CompiledGraph>& graph : m_owned) {
        std::vector<ExecutionEvent> own = graph->take_events();
        events.insert(events.end(), own.begin(), own.end());
    }
    return events;
}

//=============================================================================================================

EngineExpected<std::uint64_t> BlockExecutor::set_parameter(std::string_view id, std::string_view parameter, const NodeParameterValue& value, std::uint64_t at)
{
    std::shared_ptr<CompiledGraph> latest;
    const CompiledGraph* running = nullptr;
    {
        std::lock_guard lock(m_control);
        CompiledGraph* pending = m_pending.load(std::memory_order_acquire);
        CompiledGraph* active = m_active.load(std::memory_order_acquire);
        CompiledGraph* target = pending ? pending : active;
        if (target == nullptr) {
            return engine_error(EngineErrorCode::InvalidGraph, "there is no graph");
        }
        const std::vector<NodeParameterInfo> infos = target->parameters(id);
        const auto info = std::ranges::find(infos, parameter, &NodeParameterInfo::id);
        if (info == infos.end() || info->apply != ParameterApply::Restart) {
            // While m_control is held no swap can be posted, so the target is the graph that will run the change
            return target->set_parameter(id, parameter, value, at);
        }
        const auto it = std::ranges::find_if(m_owned, [target](const auto& owned) { return owned.get() == target; });
        latest = *it;
        running = m_running.load(std::memory_order_acquire) ? active : nullptr;
    }
    // A restart: rebuild off the real-time path, then swap the new graph in at the next block boundary
    auto rebuilt = latest->rebuild(id, parameter, value, running);
    if (!rebuilt) {
        return std::unexpected(rebuilt.error());
    }
    auto swapped = swap(std::move(rebuilt->first));
    if (!swapped) {
        return std::unexpected(swapped.error());
    }
    return rebuilt->second;
}

//=============================================================================================================

EngineExpected<NodeParameterValue> BlockExecutor::parameter(std::string_view id, std::string_view parameter) const
{
    std::lock_guard lock(m_control);
    const CompiledGraph* pending = m_pending.load(std::memory_order_acquire);
    const CompiledGraph* target = pending ? pending : m_active.load(std::memory_order_acquire);
    if (target == nullptr) {
        return engine_error(EngineErrorCode::InvalidGraph, "there is no graph");
    }
    return target->parameter(id, parameter);
}

//=============================================================================================================

std::vector<ParameterCommit> BlockExecutor::retire_parameters()
{
    std::lock_guard lock(m_control);
    std::vector<ParameterCommit> commits = std::move(m_retiredCommits);
    m_retiredCommits.clear();
    for (const std::shared_ptr<CompiledGraph>& graph : m_owned) {
        std::vector<ParameterCommit> own = graph->retire_parameters();
        commits.insert(commits.end(), std::make_move_iterator(own.begin()), std::make_move_iterator(own.end()));
    }
    std::ranges::sort(commits, {}, &ParameterCommit::ticket);
    return commits;
}

//=============================================================================================================

void BlockExecutor::start_watchdog()
{
    // Called with m_control held, while run() runs
    if (!m_running.load(std::memory_order_acquire) || m_watchPeriod.count() <= 0 ||
        std::ranges::none_of(m_owned, [](const std::shared_ptr<CompiledGraph>& graph) { return graph->watched() || graph->timing(); })) {
        return;
    }
    std::lock_guard lock(m_watchMutex);
    if (m_watchdog.joinable()) {
        return;
    }
    m_watchStop = false;
    m_watchdog = std::thread([this, period = m_watchPeriod] {
        std::unique_lock wait(m_watchMutex);
        while (!m_watchStop) {
            m_watchWake.wait_for(wait, period);
            if (m_watchStop) {
                break;
            }
            wait.unlock();
            {
                std::lock_guard control(m_control);
                const auto now = std::chrono::steady_clock::now();
                for (const std::shared_ptr<CompiledGraph>& graph : m_owned) {
                    static_cast<void>(graph->check_hangs(now));
                    static_cast<void>(graph->collect_timing());
                }
            }
            wait.lock();
        }
    });
}

//=============================================================================================================

void BlockExecutor::stop_watchdog()
{
    std::thread watchdog;
    {
        std::lock_guard lock(m_watchMutex);
        m_watchStop = true;
        watchdog = std::move(m_watchdog);
    }
    m_watchWake.notify_all();
    if (watchdog.joinable()) {
        watchdog.join();
    }
}

//=============================================================================================================

void BlockExecutor::collect()
{
    // m_pending before m_active: see the file comment
    const CompiledGraph* pending = m_pending.load(std::memory_order_acquire);
    const CompiledGraph* active = m_active.load(std::memory_order_acquire);
    std::erase_if(m_owned, [this, pending, active](const std::shared_ptr<CompiledGraph>& owned) {
        if (owned.get() == pending || owned.get() == active) {
            return false;
        }
        std::vector<ExecutionEvent> events = owned->take_events();
        m_retiredEvents.insert(m_retiredEvents.end(), events.begin(), events.end());
        std::vector<ParameterCommit> commits = owned->retire_parameters();
        m_retiredCommits.insert(m_retiredCommits.end(), std::make_move_iterator(commits.begin()), std::make_move_iterator(commits.end()));
        static_cast<void>(owned->collect_timing()); // for whoever still holds the graph
        return true;
    });
}
