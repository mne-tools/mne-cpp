//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     graph_executor.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Stateless executor that runs an @ref mne::PipelineGraph in topological order and compiles streaming graphs for the block executor.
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
 * Streaming graphs (@ref mne::GraphExecutor::compile_stream "compile_stream") run on the engine's block
 * executor instead: the nodes come from the @ref mne::NodeRegistry by op type, are compiled into a
 * @ref mne::CompiledGraph and run block by block by the @ref mne::BlockExecutor, offline or in real time.
 */

#ifndef ENGINE_GRAPH_EXECUTOR_H
#define ENGINE_GRAPH_EXECUTOR_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "compiled_graph.h"
#include "engine_error.h"
#include "engine_global.h"
#include "node_registry.h"
#include <mne/mna/mna_types.h>
#include <mne/mna/pipeline_node.h>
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
 * Batch nodes run whole-recording operations once; a streaming graph is compiled into a CompiledGraph by
 * compile_stream() and run block by block by the BlockExecutor.
 *
 * @brief Stateless batch runner for an @ref PipelineGraph and compiler of streaming ones.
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

    //=========================================================================================================
    /**
     * Compiles a streaming graph for the BlockExecutor: checks its structure (PipelineGraph::validate()), applies
     * the parameter tree and builds one node per pipeline node with @p registry (NodeRegistry::instantiate()).
     * Nodes of @p running with the same id, op type and attributes are taken over with their state, so the result
     * can be swapped in while @p running runs (BlockExecutor::swap()).
     *
     * @param[in,out] graph      The pipeline graph; its nodes get the attributes of the parameter tree.
     * @param[in]     options    Block length.
     * @param[in]     running    The graph that runs now, or nullptr.
     * @param[in]     registry   The node types.
     *
     * @return The compiled graph, or InvalidGraph with the problems found, or the error of a node.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static EngineExpected<std::shared_ptr<CompiledGraph>> compile_stream(PipelineGraph& graph, const CompileOptions& options = {},
                                                                                       const CompiledGraph* running = nullptr,
                                                                                       const NodeRegistry& registry = NodeRegistry::instance());

    //=========================================================================================================
    /**
     * The first half of compile_stream(): checks the structure of a streaming graph, applies its parameter tree and
     * builds its node graph, so a caller can set policies and clocks before compiling it (Engine::load_setup()).
     *
     * @param[in,out] graph      The pipeline graph; its nodes get the attributes of the parameter tree.
     * @param[in]     running    The graph that runs now, whose matching nodes are taken over, or nullptr.
     * @param[in]     registry   The node types.
     *
     * @return The node graph, or InvalidGraph with the problems found, or the error of a node's factory.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static EngineExpected<NodeGraph> instantiate_stream(PipelineGraph& graph, const CompiledGraph* running = nullptr,
                                                                      const NodeRegistry& registry = NodeRegistry::instance());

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
