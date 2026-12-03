//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     graph_executor.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Stateless executor that runs an @ref mne::PipelineGraph in topological order, in batch or stream mode, and reports progress.
 *
 * @ref mne::GraphExecutor is the bridge between the declarative
 * @ref mne::PipelineGraph and the live op functions registered with
 * @ref mne::OperationRegistry. @ref mne::GraphExecutor::execute "execute" walks the topologically-sorted
 * node list, feeds each one its inputs from the @ref mne::GraphExecutor::Context
 * result map (keyed by @c nodeId::portName) plus the @c graph_inputs
 * map, invokes the registered op function and stores the outputs
 * back into the context; @ref mne::GraphExecutor::execute_incremental "execute_incremental" restricts the
 * walk to dirty nodes and their downstream dependents so a
 * parameter tweak does not re-run the whole pipeline.
 *
 * Stream mode (@ref mne::GraphExecutor::start_stream "start_stream" / @ref mne::GraphExecutor::stop_stream "stop_stream") targets MNE Scan:
 * instead of calling op functions, the executor asks a host-supplied
 * @ref mne::GraphExecutor::PluginFactory "PluginFactory" for a live @c QObject per node, applies
 * @ref mne::ParameterTree values to the plugin's attributes, and wires
 * up port connections so the graph drives a continuously-running
 * real-time pipeline. The mna library deliberately holds plugins
 * as @c QObject* to avoid pulling in MNE Scan as a dependency.
 */

#ifndef ENGINE_GRAPH_EXECUTOR_H
#define ENGINE_GRAPH_EXECUTOR_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "engine_global.h"
#include <mne/mna/pipeline_node.h>
#include <mne/mna/mna_types.h>
#include <mne/mna/project_verification.h>

#include <mne/base/json.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class PipelineGraph;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Executes a computational graph by traversing nodes in topological order and invoking registered operation
 * functions, external programs (IPC nodes) or interpreters (Script nodes).
 *
 * Results are stored as "nodeId::portName"; graph inputs as "graph::portName". Checks and parameter bindings see
 * the scalar values among them (numbers, booleans, text); {{name}} placeholders in IPC arguments and scripts are
 * replaced by the text of a node input or attribute.
 *
 * @brief Stateless batch and stream-mode runner for an @ref PipelineGraph.
 *
 * @snippet ex_mna/main.cpp mna_graph_execute
 */
class ENGINESHARED_EXPORT GraphExecutor
{
public:
    //=========================================================================================================
    /**
     * Checks a graph before it runs: its structure (PipelineGraph::validate()) and every node against the schema of its
     * op type in the OperationRegistry (OperationRegistry::validate()).
     *
     * @param[in] graph   The graph.
     *
     * @return The problems found; empty if the graph can run.
     *
     * @since 3.0.0
     */
    static StringList validate(const PipelineGraph& graph);

    /** Intermediate results between nodes. */
    struct Context
    {
        PortValues results;       ///< "nodeId::portName" → value
        PortValues graph_inputs;  ///< Graph-level inputs (populated before execution)
        std::string aborted_node; ///< Node whose failed "error" check stopped the run (empty if it ran to the end)
    };

    /**
     * Stream execution context: graph nodes and the live plugin instances that run them.
     *
     * Used by MNE Scan to wire a PipelineGraph to running plugins; the host application knows their type.
     */
    struct StreamContext
    {
        PipelineGraph* graph = nullptr;                            ///< The pipeline graph (owned externally)
        std::map<std::string, std::shared_ptr<void>> live_plugins; ///< nodeId → live plugin
        bool running = false;                                      ///< Whether the stream is active
        StringList execution_order;                                ///< Topological order used for startup/shutdown
    };

    //=========================================================================================================
    /**
     * Executes the full graph in topological order.
     *
     * @param[in,out] graph          The graph; parameter bindings and node verification are updated.
     * @param[in]     graph_inputs   Named inputs fed into graph-level input ports.
     *
     * @return The execution context with all results.
     */
    static Context execute(PipelineGraph& graph, const PortValues& graph_inputs = {});

    //=========================================================================================================
    /**
     * Executes only dirty nodes and their downstream dependents.
     *
     * @param[in,out] graph     The graph.
     * @param[in,out] context   Prior results; updated with the new ones.
     */
    static void execute_incremental(PipelineGraph& graph, Context& context);

    //=========================================================================================================
    /**
     * Executes a single node.
     *
     * @param[in] node     The node.
     * @param[in] inputs   Input values keyed by port name.
     *
     * @return Output values keyed by port name; IPC and Script nodes give "stdout", "stderr" (std::string) and
     *         "exit_code" (int, -1 if the program did not run to completion).
     */
    static PortValues execute_node(const PipelineNode& node, const PortValues& inputs);

    /** Receives the id of each node before it runs and its 1-based index out of the total. */
    using ProgressCallback = std::function<void(std::string_view node_id, int current, int total)>;

    /** @param[in] callback   Progress callback; an empty callback disables reporting. */
    static void set_progress_callback(ProgressCallback callback);

    /** Creates the live plugin of a node from its op type, or nullptr if the op type is unknown. */
    using PluginFactory = std::function<std::shared_ptr<void>(std::string_view op_type)>;

    //=========================================================================================================
    /**
     * Starts stream-mode execution: validates the graph, sorts it, applies the parameter tree and creates a
     * live plugin per node. Wiring the plugins together is up to the host application.
     *
     * @param[in,out] graph     The pipeline graph.
     * @param[in]     factory   Creates the live plugin of an op type.
     *
     * @return The stream context; running tells whether startup succeeded.
     */
    static StreamContext start_stream(PipelineGraph& graph, const PluginFactory& factory);

    //=========================================================================================================
    /**
     * Stops a running stream, releasing the plugins in reverse topological order.
     *
     * @param[in,out] context   The stream context.
     */
    static void stop_stream(StreamContext& context);

private:
    /** Copies every "nodeId/attrKey" value of the graph's parameter tree into that node's attributes. */
    static void apply_param_tree(PipelineGraph& graph);

    /** Runs one node with its verification; returns false if a failed "error" check stops the run. */
    static bool run_node(PipelineGraph& graph, PipelineNode& node, Context& context);

    /** Evaluates the node's checks of one phase against its attributes, inputs and outputs. */
    static std::vector<ProjectVerificationResult> run_checks(const PipelineGraph& graph, const PipelineNode& node, std::string_view phase, const JSONObject& scope);
};

} // namespace mne

#endif // ENGINE_GRAPH_EXECUTOR_H
