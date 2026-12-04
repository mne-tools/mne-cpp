//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     execution_event.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ExecutionEvent: what the executor reports from the real-time path (overruns, hangs, degradation, silenced outputs).
 *
 * The real-time threads write events into a lock-free ring that the compiled graph preallocates; the control side
 * takes them (CompiledGraph::take_events(), BlockExecutor::take_events()). Writing allocates nothing and never
 * waits; when the ring is full, the event is counted as lost.
 */

#ifndef ENGINE_EXECUTION_EVENT_H
#define ENGINE_EXECUTION_EVENT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "engine_global.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <string_view>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * What happened.
 *
 * @since 3.0.0
 */
enum class ExecutionEventKind : std::uint8_t
{
    Overrun,              /**< A node exceeded its budget overrun_limit times in a row; value: its last time in ns. */
    Bypassed,             /**< The watchdog bypassed a node. */
    Stopped,              /**< The watchdog stopped a node. */
    Hang,                 /**< A node has been in process() longer than its hang timeout; value: the time so far in ns. */
    Dropped,              /**< An isolated node was still busy and missed a block (reported once per run of misses). */
    Degraded,             /**< Overload degraded the graph one step; value: the new degradation step. */
    Recovered,            /**< The graph recovered one step; value: the new degradation step. */
    SilencedByFault,      /**< An output to a person went silent: it or a node it reads from failed a block; value: index of that node. @since 3.0.0 */
    SilencedByDeadline,   /**< An output to a person went silent: a node it reads from exceeded its budget, hangs, or was bypassed or stopped; value: index of that node. @since 3.0.0 */
    SilencedByConfidence, /**< An output to a person went silent: a model it reads from reported a confidence below its threshold; value: index of the model. @since 3.0.0 */
    Resumed               /**< An output to a person resumed on CompiledGraph::resume_person_outputs(). @since 3.0.0 */
};

//=============================================================================================================
/**
 * @brief One event of the executor: what happened, to which node, in which block.
 *
 * @snippet ex_engine_setup/main.cpp engine_setup_run
 *
 * @since 3.0.0
 */
struct ExecutionEvent
{
    static constexpr std::uint32_t kGraph = 0xFFFFFFFFU; /**< Node index of an event of the whole graph. */

    ExecutionEventKind kind = ExecutionEventKind::Overrun; /**< What happened. */
    std::uint32_t node = kGraph;                           /**< Index of the node in CompiledGraph::order() (the output, for a silenced output), or kGraph. */
    std::uint64_t block = 0;                               /**< Blocks the graph had processed when it happened. */
    std::int64_t value = 0;                                /**< A time in ns, a degradation step or the index of the node that caused it, see ExecutionEventKind. */
};

//=============================================================================================================
/**
 * @param[in] kind   An event kind.
 *
 * @return Its name, e.g. "Overrun".
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::string_view to_string(ExecutionEventKind kind) noexcept;

} // namespace mne

#endif // ENGINE_EXECUTION_EVENT_H
