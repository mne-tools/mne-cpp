//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     pipeline_graph.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    In-memory directed acyclic graph of @ref mne::PipelineNode operations — connectivity, validation, topological sort and serialization.
 *
 * @ref mne::PipelineGraph is the executable spine of an MNA project: a
 * collection of @ref mne::PipelineNode operations wired together through
 * named @ref mne::PipelinePort connections, surrounded by graph-level inputs
 * and outputs that expose the pipeline to its host application,
 * and parametrised by a shared @ref mne::ParameterTree.
 *
 * The class owns four responsibilities. (1) @em Composition: add /
 * remove nodes, look them up by id, and @ref mne::PipelineGraph::connect "connect" output ports
 * to input ports by name. (2) @em Validation: @ref mne::PipelineGraph::validate "validate" checks
 * acyclicity, that every source node exists and that
 * @ref mne::PortDataKind "PortDataKind" matches across each edge; the check of every node against
 * its operation schema is the engine's (@c GraphExecutor::validate in @c <mne/engine/graph_executor.h>).
 * (3) @em Scheduling:
 * @c mne::PipelineGraph::topological_sort "topological_sort", @c mne::PipelineGraph::upstream_nodes "upstream_nodes", @c mne::PipelineGraph::downstream_nodes "downstream_nodes"
 * and @c mne::PipelineGraph::dirty_nodes "dirty_nodes" feed the executor's incremental re-run
 * logic. (4) @em Persistence: lossless JSON and CBOR round-trip
 * mirroring the @ref mne::MnaFile codec choices.
 */

#ifndef MNA_PIPELINE_GRAPH_H
#define MNA_PIPELINE_GRAPH_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mna_global.h"
#include "pipeline_node.h"
#include "parameter_tree.h"
#include "pipeline_port.h"

#include <mne/base/cbor.h>
#include <mne/base/json.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Directed acyclic graph of processing nodes forming a computational pipeline.
 *
 * @brief In-memory DAG of @ref PipelineNode operations with validation, topological sort and JSON/CBOR persistence.
 *
 * @snippet ex_mna/main.cpp mna_graph_build
 */
class MNASHARED_EXPORT PipelineGraph
{
public:
    /** @param[in] node   The node to append. */
    void add_node(PipelineNode node);

    /** @param[in] node_id   Id of the node to remove; nothing happens if there is none. */
    void remove_node(std::string_view node_id);

    /** @param[in] node_id   A node id. @return The node, or nullptr if there is none. */
    PipelineNode* find_node(std::string_view node_id);

    /** @param[in] node_id   A node id. @return The node, or nullptr if there is none. */
    const PipelineNode* find_node(std::string_view node_id) const;

    /** @param[in] node_id   Id of a node of this graph. @return The node; throws std::out_of_range if there is none. */
    PipelineNode& node(std::string_view node_id);

    /** @param[in] node_id   Id of a node of this graph. @return The node; throws std::out_of_range if there is none. */
    const PipelineNode& node(std::string_view node_id) const;

    /** @return The nodes in insertion order. */
    std::vector<PipelineNode>& nodes();

    /** @return The nodes in insertion order. */
    const std::vector<PipelineNode>& nodes() const;

    /** @param[in] node_id   A node id. @return Whether the graph has the node. */
    bool has_node(std::string_view node_id) const;

    std::vector<PipelinePort> graph_inputs;  ///< Named, typed entry points
    std::vector<PipelinePort> graph_outputs; ///< Named, typed exit points

    ParameterTree param_tree; ///< Hierarchical parameter store with formula-driven bindings

    //=========================================================================================================
    /**
     * Connects an output port of one node to an input port of another by setting the source of the input port.
     *
     * @param[in] src_node_id     Id of the node providing the output.
     * @param[in] src_port_name   Name of the output port on the source node.
     * @param[in] dst_node_id     Id of the node receiving the input.
     * @param[in] dst_port_name   Name of the input port on the destination node.
     *
     * @return Whether both ports exist and were connected.
     */
    bool connect(std::string_view src_node_id, std::string_view src_port_name, std::string_view dst_node_id, std::string_view dst_port_name);

    //=========================================================================================================
    /**
     * Checks the structure of the graph: every source node exists, there is no cycle and the data kinds of the two
     * ends of every edge agree. The operation schemas of the nodes are checked by GraphExecutor::validate() in
     * mne_engine.
     *
     * @return The problems found; empty if the structure is valid.
     */
    StringList validate() const;

    /** @return The node ids in an order where every node follows the nodes it reads from; ready nodes by id. */
    StringList topological_sort() const;

    /** @param[in] node_id   A node id. @return The nodes it reads from, directly or indirectly, nearest first. */
    StringList upstream_nodes(std::string_view node_id) const;

    /** @param[in] node_id   A node id. @return The nodes that read from it, directly or indirectly, nearest first. */
    StringList downstream_nodes(std::string_view node_id) const;

    /** @return The ids of the nodes that need re-execution. */
    StringList dirty_nodes() const;

    /** @return The graph as a JSON object. */
    JSONObject to_json() const;

    /** @param[in] json   A graph as written by to_json(). @return The graph. */
    static PipelineGraph from_json(const JSONObject& json);

    /** @return The graph as a CBOR map. */
    CBORMap to_cbor() const;

    /** @param[in] cbor   A graph as written by to_cbor(). @return The graph. */
    static PipelineGraph from_cbor(const CBORMap& cbor);

private:
    std::vector<PipelineNode> m_nodes;
};

} // namespace mne

#endif // MNA_PIPELINE_GRAPH_H
