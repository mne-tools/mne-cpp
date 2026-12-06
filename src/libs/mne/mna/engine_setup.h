//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     engine_setup.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    EngineSetup: the setup document of an engine (sources, graph, parameters, policies, outputs, execution, safety).
 *
 * A setup describes a streaming graph completely, so it can be saved with a project and run again exactly: the
 * sources (devices by URI, recordings by path) with the reference that forms the blocks and their declared clocks,
 * the processing graph with its parameter tree, the policy of each node (degradation level, essential, watchdog
 * budget, isolation), the named outputs and how it runs (block length, threads, block budget). A Project holds
 * its setups next to its pipeline, so they are stored in the same .mna (JSON) or .mnx (CBOR) file; mne_engine
 * compiles and runs them (Engine::load_setup()). The document is plain data: reading and writing it needs no
 * engine.
 */

#ifndef MNA_ENGINE_SETUP_H
#define MNA_ENGINE_SETUP_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mna_global.h"
#include "pipeline_graph.h"

#include <mne/base/cbor.h>
#include <mne/base/json.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief A source of a setup: a node type of the engine's NodeRegistry with its attributes, and its clock.
 *
 * @snippet ex_engine_setup/main.cpp engine_setup_sources
 *
 * @since 3.0.0
 */
struct MNASHARED_EXPORT SetupSource
{
    std::string id;                     /**< Node id; the graph's nodes read from it by this id, port "out". */
    std::string type = "stream_source"; /**< Node type: "stream_source" (attribute uri) or "recording_source" (attribute path). */
    JSONObject attributes;              /**< Attributes of the node, e.g. {"uri": "fiff://...?realtime=1"}. */
    bool reference = false;             /**< Forms the blocks; the first source if none is marked. */
    std::string clock_domain;           /**< Declared clock domain (devices on one clock); empty: the source's own clock. */
    std::uint64_t ticks_per_second = 0; /**< Domain ticks per second, with clock_domain. */
    std::uint64_t ticks_per_sample = 1; /**< Domain ticks per sample, with clock_domain. */
    std::int64_t origin_tick = 0;       /**< Domain tick of sample 0, with clock_domain. */

    /** @return The source as a JSON object; the clock keys only with a clock domain. */
    JSONObject to_json() const;

    /** @param[in] json   A source as written by to_json(). @return The source. */
    static SetupSource from_json(const JSONObject& json);

    /** @param[in] other   Another source. @return Whether both are the same. */
    bool operator==(const SetupSource& other) const = default;
};

//=============================================================================================================
/**
 * @brief A named output of a setup: an output port of one of its nodes.
 *
 * @snippet ex_engine_setup/main.cpp engine_setup_document
 *
 * @since 3.0.0
 */
struct MNASHARED_EXPORT SetupOutput
{
    std::string name; /**< Name the output is known by. */
    std::string node; /**< Node id. */
    std::string port; /**< Output port of the node; empty for its only one. */

    /** @return The output as a JSON object. */
    JSONObject to_json() const;

    /** @param[in] json   An output as written by to_json(). @return The output. */
    static SetupOutput from_json(const JSONObject& json);

    /** @param[in] other   Another output. @return Whether both are the same. */
    bool operator==(const SetupOutput& other) const = default;
};

//=============================================================================================================
/**
 * @brief How a setup runs: block length, threads, lanes and teams, overload handling, waits.
 *
 * @snippet ex_engine_setup/main.cpp engine_setup_document
 *
 * @since 3.0.0
 */
struct MNASHARED_EXPORT SetupExecution
{
    std::int64_t block_size = 100; /**< Samples per block of the reference source. */
    bool parallel = false;         /**< Runs on a thread pool: independent nodes at once, partitioned nodes on teams. */
    int threads = 0;               /**< Workers of the pool; 0 shares the process-wide pool. */
    int lanes = 0;                 /**< Most nodes at the same time; 0 for as many as the graph has side by side. */
    int team_size = 0;             /**< Partitions of a partitioned node; 0 for the pool's threads + 1, 1 for no teams. */
    double block_budget_us = 0.0;  /**< Longest processing of a block before overload degrades the graph; 0: none. */
    int overload_blocks = 3;       /**< Blocks over the budget in a row that degrade one step. */
    int recovery_blocks = 100;     /**< Blocks under half the budget in a row that recover one step. */
    double timeout_ms = 1000.0;    /**< Longest wait for a block. */
    std::int64_t max_blocks = 0;   /**< Blocks after which a run ends; 0 runs to the end of the sources. */
    bool timing = false;           /**< Times every block and node on the cycle counter (CompileOptions::timing), for latency reports; stored only when set. @since 3.0.0 */

    /** @return The execution settings as a JSON object. */
    JSONObject to_json() const;

    /** @param[in] json   Settings as written by to_json(); missing keys keep their defaults. @return The settings. */
    static SetupExecution from_json(const JSONObject& json);

    /** @param[in] other   Other settings. @return Whether both are the same. */
    bool operator==(const SetupExecution& other) const = default;
};

//=============================================================================================================
/**
 * The setup document of an engine. Its graph holds the processing nodes in streaming mode; their input ports name
 * the sources and each other by id. Policies are kept per node id as JSON, in the form mne_engine's
 * node_policy_from_json() reads.
 *
 * @brief An engine setup: sources, streaming graph with parameters, node policies, outputs, execution and safety policy.
 *
 * @snippet ex_engine_setup/main.cpp engine_setup_document
 *
 * @since 3.0.0
 */
class MNASHARED_EXPORT EngineSetup
{
public:
    std::string name;                 /**< Name of the setup within its project. */
    std::string description;          /**< What it does. */
    std::vector<SetupSource> sources; /**< Its sources. */
    PipelineGraph graph;              /**< The processing nodes and their parameter tree. */
    JSONObject policies;              /**< Node id -> policy. */
    std::vector<SetupOutput> outputs; /**< Named outputs. */
    SetupExecution execution;         /**< How it runs. */
    JSONObject safety;                /**< The application's safety policy, as mne_engine's safety_policy_from_json() reads it; empty: the defaults. @since 3.0.0 */
    JSONObject extras;                /**< Unknown keys preserved for lossless round-trip. */

    /** @return The setup as a JSON object. */
    JSONObject to_json() const;

    /** @param[in] json   A setup as written by to_json(). @return The setup; unknown keys go to extras. */
    static EngineSetup from_json(const JSONObject& json);

    /** @return The setup as a CBOR map with the same keys and values. */
    CBORMap to_cbor() const;

    /** @param[in] cbor   A setup as written by to_cbor(). @return The setup. */
    static EngineSetup from_cbor(const CBORMap& cbor);
};

} // namespace mne

#endif // MNA_ENGINE_SETUP_H
