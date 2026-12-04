//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     node_policy.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    NodePolicy, OutputSafety and SafetyPolicy: how the executor treats a node and an output to a person.
 *
 * Degradation order: a node with a degradation level above 0 may be degraded when the graph is overloaded, the
 * nodes of level 1 first, then those of level 2, and so on; degrading a node also degrades every node that reads
 * from it. Sources and essential nodes (outputs to a person, safety) are never degraded; a graph in which they
 * would be does not compile.
 *
 * Watchdog: a node with a budget has its process() timed with the steady clock; a node that exceeds its budget in
 * overrun_limit blocks in a row is reported and, as configured, bypassed or stopped. A node with a hang timeout
 * that is still in process() after it is reported as hung by the control side and stopped once it returns. An
 * isolated node runs on a thread of its own and the graph never waits for it, so even a node that hangs for good
 * blocks nothing else.
 *
 * Safety (T14.6, D36): the engine provides mechanisms with safe defaults; the end application owns its risk controls
 * and may change them, declared per output (OutputSafety) and for the graph (SafetyPolicy). Outputs to a person
 * (NodeSpec::person_output) are essential. An incident at an output to a person is a fault, a missed deadline (an
 * exceeded budget, a hang, a bypassed or stopped node), a confidence below threshold of a model it reads from, or a
 * block that would exceed the energy of its OutputLimit. By default the output goes silent until
 * CompiledGraph::resume_person_outputs(); per output and cause it may instead hold its last value, continue, or call
 * the application's SafetyHandler, and it may resume by itself in the first block without a cause. Every incident,
 * reaction, resume, clamp and declared hold is reported as an ExecutionEvent.
 */

#ifndef ENGINE_NODE_POLICY_H
#define ENGINE_NODE_POLICY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "engine_error.h"
#include "engine_global.h"
#include "execution_event.h"
#include "node.h"
#include <mne/base/duration_histogram.h>
#include <mne/base/json.h>
#include <mne/base/realtime.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <span>
#include <string_view>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * What overload does to a degraded node.
 *
 * @since 3.0.0
 */
enum class OverloadAction : std::uint8_t
{
    Skip,    /**< The node and the nodes that read from it do not run. */
    Decimate /**< The node and the nodes that read from it run on every decimation-th block only. */
};

//=============================================================================================================
/**
 * What the watchdog does with a node that overran its budget overrun_limit times in a row, or hangs.
 *
 * @since 3.0.0
 */
enum class OverrunAction : std::uint8_t
{
    Report, /**< Only report it; the node keeps running. Essential nodes are only reported. */
    Bypass, /**< The node no longer runs; its first input passes to its first output (if they have the same channels), other outputs are zero. */
    Stop    /**< The node no longer runs; its outputs are zero. */
};

//=============================================================================================================
/**
 * How a node runs now.
 *
 * @since 3.0.0
 */
enum class NodeState : std::uint8_t
{
    Active,   /**< Runs every block. */
    Degraded, /**< Skipped or decimated by the degradation order. */
    Bypassed, /**< Bypassed by the watchdog. */
    Stopped   /**< Stopped by the watchdog. */
};

//=============================================================================================================
/**
 * A safety net for an output to a person, enforced by the engine on what the output receives, in the block it
 * receives it, without allocating. Samples whose magnitude exceeds the amplitude are clamped to it (NaN to 0) and
 * reported (ExecutionEventKind::Clamped). The energy is the sum of the squared samples of all channels times the
 * sample period (unit^2 s, e.g. A^2 s for a current; times the load resistance, joules) over every window of the
 * given length; a block that would exceed it is an incident (ExecutionEventKind::IncidentLimit): by default the block
 * is withheld (the output receives zeros) and the output stays silent until CompiledGraph::resume_person_outputs()
 * (OutputSafety::on_limit, OutputSafety::resume). It complements, and does not replace, limits in the hardware.
 *
 * @brief Limits of an output to a person: amplitude clamp and energy cap over a sliding window.
 *
 * @snippet ex_engine/main.cpp engine_safety
 *
 * @since 3.0.0
 */
struct OutputLimit
{
    double amplitude = 0.0;             /**< Largest magnitude of a sample, in the unit of the signal; 0: no clamp. */
    double energy = 0.0;                /**< Largest energy over any window, in unit^2 s; 0: no cap. */
    std::chrono::nanoseconds window{0}; /**< Length of the sliding window of the energy cap. */

    /** @return Whether any limit is set. */
    [[nodiscard]] bool active() const noexcept
    {
        return amplitude > 0.0 || energy > 0.0;
    }

    /**
     * @param[in] other   Another limit.
     *
     * @return Whether both are the same.
     */
    bool operator==(const OutputLimit& other) const = default;
};

//=============================================================================================================
/**
 * What an output to a person receives during an incident.
 *
 * @since 3.0.0
 */
enum class SafetyReaction : std::uint8_t
{
    Silence,  /**< Zeros: the device plays silence (the default). */
    Hold,     /**< The last sample it received, per channel, held. */
    Continue, /**< Its inputs, as without the incident; the incident is only reported. */
    Handler   /**< What the application's SafetyHandler writes (SafetyPolicy::handler). */
};

//=============================================================================================================
/**
 * How an output to a person leaves an incident.
 *
 * @since 3.0.0
 */
enum class ResumeMode : std::uint8_t
{
    Manual,   /**< Only CompiledGraph::resume_person_outputs() (the default). */
    Automatic /**< By itself, in the first block in which no cause occurs before the output runs. */
};

//=============================================================================================================
/**
 * The risk controls of one output to a person, all in the setup document so they can be audited. The defaults
 * are the safe ones; every other value is a decision of the application.
 *
 * @brief Risk controls of an output to a person: limits, reaction per cause of an incident, resume, declared hold.
 *
 * @snippet ex_engine/main.cpp engine_safety
 *
 * @since 3.0.0
 */
struct OutputSafety
{
    OutputLimit limit{};                                    /**< Amplitude clamp and energy cap; none by default. */
    SafetyReaction on_fault = SafetyReaction::Silence;      /**< When it or a node it reads from fails a block. */
    SafetyReaction on_deadline = SafetyReaction::Silence;   /**< When such a node exceeds its budget, hangs, or is bypassed or stopped. */
    SafetyReaction on_confidence = SafetyReaction::Silence; /**< When a model it reads from reports a confidence below its threshold. */
    SafetyReaction on_limit = SafetyReaction::Silence;      /**< When a block would exceed the energy cap of its limit. */
    ResumeMode resume = ResumeMode::Manual;                 /**< How it leaves an incident. */
    bool hold_on_underrun = false;                          /**< Declares that its device may hold its last value on underrun (StreamInfo::holdLastDeclared); reported as HoldDeclared. */

    /**
     * @param[in] other   Other controls.
     *
     * @return Whether both are the same.
     */
    bool operator==(const OutputSafety& other) const = default;
};

//=============================================================================================================
/**
 * @brief How the executor treats a node: degradation order, essential outputs, watchdog budget, isolation, confidence threshold, output safety.
 *
 * @snippet ex_engine_setup/main.cpp engine_setup_policy
 *
 * @since 3.0.0
 */
struct NodePolicy
{
    int degradation_level = 0;                      /**< 0: never degraded; under overload level 1 goes first, then 2, ... */
    bool essential = false;                         /**< Never degraded, bypassed or stopped: an output to a person, a safety output. */
    OverloadAction overload = OverloadAction::Skip; /**< What degradation does to the node. */
    std::uint32_t decimation = 2;                   /**< With Decimate: runs on every decimation-th block. */
    std::chrono::nanoseconds budget{0};             /**< Time per block; 0 for no watchdog budget. */
    std::uint32_t overrun_limit = 3;                /**< Overruns in a row before the overrun action. */
    OverrunAction overrun = OverrunAction::Report;  /**< What the watchdog does after overrun_limit overruns, or on a hang. */
    std::chrono::nanoseconds hang_timeout{0};       /**< A call longer than this is a hang; 0 for no hang detection. */
    bool isolated = false;                          /**< Runs on a thread of its own; the graph never waits for it. Only for nodes nothing reads from. */
    double confidence_threshold = 0.0;              /**< Model nodes: a confidence below it silences the outputs to a person that read from the node; 0: none. @since 3.0.0 */
    OutputSafety output{};                          /**< Outputs to a person: limits, reactions to incidents, resume, declared hold. @since 3.0.0 */

    /**
     * @param[in] other   Another policy.
     *
     * @return Whether both are the same.
     */
    bool operator==(const NodePolicy& other) const = default;
};

//=============================================================================================================
/**
 * @brief What a node did since its graph was compiled: calls, errors, overruns, times and its state.
 *
 * @snippet ex_engine_setup/main.cpp engine_setup_run
 *
 * @since 3.0.0
 */
struct NodeStats
{
    std::uint64_t calls = 0;             /**< Calls of process() or of a team's process_partition() round. */
    std::uint64_t errors = 0;            /**< Blocks the node failed. */
    std::uint64_t overruns = 0;          /**< Blocks over its budget. */
    std::uint64_t skipped = 0;           /**< Blocks it did not run: degraded, or its source had no samples. */
    std::uint64_t dropped = 0;           /**< Blocks an isolated node missed because it was still busy. */
    std::chrono::nanoseconds last{0};    /**< Time of the last call. */
    std::chrono::nanoseconds longest{0}; /**< Longest call. */
    std::chrono::nanoseconds total{0};   /**< Time of all calls. */
    NodeState state = NodeState::Active; /**< How it runs now. */
    DurationSummary timing{};            /**< Distribution of its process() times as of the last CompiledGraph::collect_timing(); empty without CompileOptions::timing. @since 3.0.0 */
};

//=============================================================================================================
/**
 * Reads a policy from the JSON of a setup document: degradation_level, essential, overload ("skip", "decimate"),
 * decimation, budget_us, overrun_limit, overrun ("report", "bypass", "stop"), hang_timeout_us, isolated,
 * confidence_threshold; for outputs to a person amplitude_limit, energy_limit, energy_window_ms, on_fault,
 * on_deadline, on_confidence, on_limit ("silence", "hold", "continue", "handler"), resume ("manual", "automatic") and
 * hold_on_underrun. Missing keys keep their defaults.
 *
 * @param[in] json   The policy.
 *
 * @return The policy, or InvalidParameter for an unknown action or a value out of range.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT EngineExpected<NodePolicy> node_policy_from_json(const JSONObject& json);

//=============================================================================================================
/**
 * @param[in] policy   A policy.
 *
 * @return Its JSON form, as node_policy_from_json() reads it; keys at their defaults are left out.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT JSONObject node_policy_to_json(const NodePolicy& policy);

//=============================================================================================================
/**
 * What compile() does with a path from a model node to a stimulation output.
 *
 * @since 3.0.0
 */
enum class ModelStimulationRule : std::uint8_t
{
    Allow, /**< The graph compiles; the path is listed (CompiledGraph::model_stimulation_paths()) for the application to show or audit. */
    Refuse /**< The graph does not compile; the error names the path. */
};

//=============================================================================================================
/**
 * @brief An incident at an output to a person, as a SafetyHandler sees it.
 *
 * @snippet ex_engine/main.cpp engine_safety
 *
 * @since 3.0.0
 */
struct SafetyIncident
{
    ExecutionEventKind cause = ExecutionEventKind::IncidentFault; /**< IncidentFault, IncidentDeadline, IncidentConfidence or IncidentLimit. */
    std::uint32_t output = 0;                                     /**< Index of the output in CompiledGraph::order(). */
    std::uint32_t node = 0;                                       /**< Index of the node that caused it. */
    std::uint64_t block = 0;                                      /**< Blocks the graph had processed. */
};

//=============================================================================================================
/**
 * The application's reaction to an incident at an output to a person whose reaction is SafetyReaction::Handler.
 * Contract: called in every block of the incident on the thread that runs the output, before the output's
 * process(), with what the output would receive without the incident (clamped to its limit), writable; what the
 * handler leaves in @p inputs is what the output receives (e.g. a ramp to zero). It is noexcept and
 * MNE_NONBLOCKING: it must not allocate, lock, block or call back into the engine, and must finish well within
 * the block period. @p context is SafetyPolicy::handler_context.
 *
 * @since 3.0.0
 */
using SafetyHandler = void (*)(void* context, const SafetyIncident& incident, std::span<const BlockWriteView> inputs) noexcept MNE_NONBLOCKING;

//=============================================================================================================
/**
 * The engine detects and enforces; the application decides (D36). Stimulation driven by a model can be legitimate,
 * so the engine allows it by default and lists every such path; an application that must not stimulate from a model
 * refuses it here. The handler serves the outputs whose OutputSafety reacts with SafetyReaction::Handler; it is
 * code, so it is set by the application (Engine::set_safety_handler() for setups) and is not part of the JSON.
 *
 * @brief The safety policy of an application, applied when a graph is compiled: model-driven stimulation, handler.
 *
 * @snippet ex_engine/main.cpp engine_safety
 *
 * @since 3.0.0
 */
struct SafetyPolicy
{
    ModelStimulationRule model_to_stimulation = ModelStimulationRule::Allow; /**< A path from a model node to a stimulation output. */
    SafetyHandler handler = nullptr;                                         /**< Reaction of the outputs that react with SafetyReaction::Handler. */
    void* handler_context = nullptr;                                         /**< Passed to the handler. */

    /**
     * @param[in] other   Another policy.
     *
     * @return Whether both are the same.
     */
    bool operator==(const SafetyPolicy& other) const = default;
};

//=============================================================================================================
/**
 * Reads a safety policy from the JSON of a setup document: model_to_stimulation ("allow", "refuse"). Missing keys
 * keep their defaults; the handler is not part of the JSON.
 *
 * @param[in] json   The policy.
 *
 * @return The policy, or InvalidParameter for an unknown rule.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT EngineExpected<SafetyPolicy> safety_policy_from_json(const JSONObject& json);

//=============================================================================================================
/**
 * @param[in] policy   A safety policy.
 *
 * @return Its JSON form, as safety_policy_from_json() reads it; keys at their defaults are left out.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT JSONObject safety_policy_to_json(const SafetyPolicy& policy);

//=============================================================================================================
/**
 * @param[in] state   A node state.
 *
 * @return Its name, e.g. "Bypassed".
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::string_view to_string(NodeState state) noexcept;

//=============================================================================================================
/**
 * @param[in] reaction   A reaction to an incident.
 *
 * @return Its name, e.g. "Silence".
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::string_view to_string(SafetyReaction reaction) noexcept;

} // namespace mne

#endif // ENGINE_NODE_POLICY_H
