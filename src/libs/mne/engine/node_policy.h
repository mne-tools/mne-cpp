//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     node_policy.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    NodePolicy: how the executor treats a node under overload and when it overruns or hangs.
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
 * Safety (T14.6): outputs to a person (NodeSpec::person_output) are essential. They go silent when a node they read
 * from fails a block, exceeds its budget, is bypassed or stopped by the watchdog, hangs, or is a model whose
 * confidence output falls below its confidence_threshold.
 */

#ifndef ENGINE_NODE_POLICY_H
#define ENGINE_NODE_POLICY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "engine_error.h"
#include "engine_global.h"
#include <mne/base/json.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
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
 * @brief How the executor treats a node: degradation order, essential outputs, watchdog budget, isolation, confidence threshold.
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
};

//=============================================================================================================
/**
 * Reads a policy from the JSON of a setup document: degradation_level, essential, overload ("skip", "decimate"),
 * decimation, budget_us, overrun_limit, overrun ("report", "bypass", "stop"), hang_timeout_us, isolated,
 * confidence_threshold. Missing keys keep their defaults.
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
 * @param[in] state   A node state.
 *
 * @return Its name, e.g. "Bypassed".
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::string_view to_string(NodeState state) noexcept;

} // namespace mne

#endif // ENGINE_NODE_POLICY_H
