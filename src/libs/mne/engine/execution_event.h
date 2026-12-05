//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     execution_event.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ExecutionEvent: what the executor reports from the real-time path (overruns, hangs, degradation, incidents).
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
    Overrun,            /**< A node exceeded its budget overrun_limit times in a row; value: its last time in ns. */
    Bypassed,           /**< The watchdog bypassed a node. */
    Stopped,            /**< The watchdog stopped a node. */
    Hang,               /**< A node has been in process() longer than its hang timeout; value: the time so far in ns. */
    Dropped,            /**< An isolated node was still busy and missed a block (reported once per run of misses). */
    Degraded,           /**< Overload degraded the graph one step; value: the new degradation step. */
    Recovered,          /**< The graph recovered one step; value: the new degradation step. */
    IncidentFault,      /**< An incident at an output to a person: it or a node it reads from failed a block; value: index of that node. @since 3.0.0 */
    IncidentDeadline,   /**< An incident at an output to a person: a node it reads from exceeded its budget, hangs, or was bypassed or stopped; value: index of that node. @since 3.0.0 */
    IncidentConfidence, /**< An incident at an output to a person: a model it reads from reported a confidence below its threshold; value: index of the model. @since 3.0.0 */
    IncidentLimit,      /**< An incident at an output to a person: a block would have exceeded the energy cap of its OutputLimit; value: index of the output. @since 3.0.0 */
    ReactionTaken,      /**< The reaction of an output to a person to its incident, reported after the incident; value: the SafetyReaction. @since 3.0.0 */
    Resumed,            /**< An output to a person left its incident; value: the ResumeMode, 0 manual (resume_person_outputs()), 1 automatic. @since 3.0.0 */
    Clamped,            /**< An output to a person received samples above the amplitude of its OutputLimit, clamped; once per run of such blocks; value: samples clamped in the first. @since 3.0.0 */
    HoldDeclared,       /**< An output to a person whose device may hold its last value on underrun, as its OutputSafety declares; reported when the graph is compiled. @since 3.0.0 */
    ParameterCommitted  /**< A live parameter change of a node took effect (CompiledGraph::set_parameter()); value: the first sample it applies to. @since 3.0.0 */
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
    std::uint32_t node = kGraph;                           /**< Index of the node in CompiledGraph::order() (the output, for an event of an output to a person), or kGraph. */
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
