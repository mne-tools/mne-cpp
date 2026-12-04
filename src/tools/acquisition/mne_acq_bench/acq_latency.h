//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     acq_latency.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Engine latency runs of mne_acq_bench: amplifier-to-output latency of a replay -> filter -> trigger graph.
 *
 * A run opens synthetic://?trigger_out=1, a seeded oddball session paced in real time whose trigger output is
 * recorded back on the device's clock (OutputCapture), and runs the graph stream_source -> filter_stream ->
 * trigger_output on the engine's BlockExecutor: every trial trigger on STI 014 (passed by the filter unchanged)
 * makes the trigger node write a pulse into the output stream as early as the device takes it. The end-to-end
 * latency of a trial is the sample at which the captured pulse rises minus the sample of its trigger, both on the
 * device clock; it includes the block that has to fill, the engine's wake-up and processing, and the device's
 * output FIFO of one block. The graph is compiled with timing, so the run also reports the time of every node and
 * block from the cycle counter, against the budgets of their NodePolicy and of the run.
 */

#ifndef MNE_ACQ_BENCH_ACQ_LATENCY_H
#define MNE_ACQ_BENCH_ACQ_LATENCY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace acqbench
{

//=============================================================================================================
/**
 * What a latency run measures and for how long.
 *
 * @since 3.0.0
 */
struct LatencySettings
{
    std::string source = "synthetic"; /**< The device; only "synthetic" records its output back so far. */
    double seconds = 10.0;            /**< Duration of the run. */
    double sfreq = 5000.0;            /**< Sampling rate of the session. */
    std::size_t block = 10;           /**< Samples per block of the device and of the graph. */
    double interval = 0.05;           /**< Trial onset asynchrony in seconds, so a run has many trials. */
};

//=============================================================================================================
/**
 * The time of one node of the graph and its budget.
 *
 * @since 3.0.0
 */
struct LatencyNodeTiming
{
    std::string id;              /**< Node id: "source", "filter" or "trigger". */
    mne::DurationSummary timing; /**< Its process() times. */
    std::uint64_t calls = 0;     /**< Calls of process(). */
    std::uint64_t overruns = 0;  /**< Calls over its budget. */
    std::int64_t budgetNs = 0;   /**< NodePolicy::budget. */
};

//=============================================================================================================
/**
 * What a latency run measured and what it violated.
 *
 * @since 3.0.0
 */
struct LatencyResult
{
    std::string source;                   /**< "synthetic". */
    std::string uri;                      /**< URI the run opened. */
    double sfreq = 0.0;                   /**< Sampling rate. */
    std::size_t block = 0;                /**< Samples per block. */
    double seconds = 0.0;                 /**< Duration of the run. */
    std::uint64_t triggers = 0;           /**< Trial triggers in the input that the graph had time to answer. */
    std::uint64_t pulses = 0;             /**< Pulses in the captured output. */
    std::uint64_t matched = 0;            /**< Pulses paired with the trigger that caused them. */
    std::uint64_t missed = 0;             /**< Triggers without a pulse: deadline misses, counted, not violations. */
    std::uint64_t spurious = 0;           /**< Pulses without a trigger of their own; counted, not violations. */
    std::uint64_t lateWrites = 0;         /**< Pulses the trigger node could not write in time (TriggerOutput::missed()). */
    std::uint64_t lateCommits = 0;        /**< Pulses committed after the device had passed their first sample, so it dropped them. */
    std::uint64_t blocks = 0;             /**< Blocks the executor ran. */
    std::uint64_t overloads = 0;          /**< Blocks over the run's block budget. */
    std::uint64_t lostSamples = 0;        /**< Samples the graph's source lost. */
    std::uint64_t lostTimings = 0;        /**< Timing records lost because a ring was full. */
    std::int64_t blockBudgetNs = 0;       /**< RunOptions::block_budget. */
    mne::DurationSummary endToEnd;        /**< Trigger sample to captured pulse sample, on the device clock. */
    mne::DurationSummary graph;           /**< Time of process() per block (CompiledGraph::block_timing()). */
    std::vector<LatencyNodeTiming> nodes; /**< Per node, in the order of the graph. */
    std::vector<std::string> violations;  /**< Every failed check (cannot run, nothing paired, lost samples), empty if the run passed. */
};

//=============================================================================================================
/**
 * @param[in] source   A device name.
 *
 * @return Empty if this build can measure the latency of @p source, else why not.
 *
 * @since 3.0.0
 */
std::string latencyUnavailable(std::string_view source);

//=============================================================================================================
/**
 * Runs the graph on the device for LatencySettings::seconds and pairs every captured pulse with its trigger.
 *
 * @param[in] settings   Device, duration, rate and block.
 *
 * @return What the run measured.
 *
 * @since 3.0.0
 */
LatencyResult runLatency(const LatencySettings& settings);

//=============================================================================================================
/**
 * @param[in] result   A latency run.
 *
 * @return The run as a JSON object: counts (with missed_percent and spurious_percent), end_to_end, graph and nodes
 *         with count, min, p50, p99, p999, max and mean in microseconds, budgets, passed and violations.
 *
 * @since 3.0.0
 */
mne::JSONObject latencyJson(const LatencyResult& result);

} // namespace acqbench

#endif // MNE_ACQ_BENCH_ACQ_LATENCY_H
