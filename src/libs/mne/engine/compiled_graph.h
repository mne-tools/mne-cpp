//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     compiled_graph.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    NodeGraph, a graph of nodes built in code or from an MNA graph, and CompiledGraph, its fixed schedule.
 *
 * Compiling validates the graph (every input connected once, exactly one source, no cycle), orders it, prepares
 * every node for its inputs and allocates one buffer per output port for the longest block. Running a block is
 * then a loop over the schedule: no allocation, no lock, no lookup.
 */

#ifndef ENGINE_COMPILED_GRAPH_H
#define ENGINE_COMPILED_GRAPH_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "engine_error.h"
#include "engine_global.h"
#include "node.h"
#include <mne/base/json.h>
#include <mne/base/realtime.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class CompiledGraph;

//=============================================================================================================
/**
 * Nodes by id and the connections between their ports. Building it checks nothing; CompiledGraph::compile() does.
 *
 * @brief A graph of nodes, built in code or by NodeRegistry::instantiate() from an MNA PipelineGraph.
 *
 * @snippet ex_engine/main.cpp engine_graph
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT NodeGraph
{
public:
    /** @brief A connection from an output port to an input port; an empty port name means the node's only port. */
    struct Edge
    {
        std::string from;   /**< Id of the node that writes. */
        std::string output; /**< Its output port. */
        std::string to;     /**< Id of the node that reads. */
        std::string input;  /**< Its input port. */
    };

    //=========================================================================================================
    /**
     * Adds a node.
     *
     * @param[in] id           Unique id of the node in this graph.
     * @param[in] node         The node; it may be shared with a running graph, whose state it then carries over.
     * @param[in] attributes   The attributes the node was created from, if it came from the NodeRegistry.
     * @param[in] type         The NodeRegistry type it was created as, if it came from the NodeRegistry.
     *
     * @return The graph, to chain further calls.
     */
    NodeGraph& add(std::string id, std::shared_ptr<Node> node, JSONObject attributes = {}, std::string type = {});

    //=========================================================================================================
    /**
     * Connects an output port of one node to an input port of another.
     *
     * @param[in] from     Id of the node that writes.
     * @param[in] output   Its output port; empty for its only output.
     * @param[in] to       Id of the node that reads.
     * @param[in] input    Its input port; empty for its only input.
     *
     * @return The graph, to chain further calls.
     */
    NodeGraph& connect(std::string_view from, std::string_view output, std::string_view to, std::string_view input);

    //=========================================================================================================
    /**
     * Connects the only output of one node to the only input of another.
     *
     * @param[in] from   Id of the node that writes.
     * @param[in] to     Id of the node that reads.
     *
     * @return The graph, to chain further calls.
     */
    NodeGraph& connect(std::string_view from, std::string_view to);

    /** @return The ids in the order the nodes were added. */
    [[nodiscard]] StringList ids() const;

    /** @param[in] id   A node id. @return The node, or nullptr if there is none. */
    [[nodiscard]] std::shared_ptr<Node> node(std::string_view id) const;

    /** @param[in] id   A node id. @return The attributes it was added with; empty if there is none. */
    [[nodiscard]] const JSONObject& attributes(std::string_view id) const;

    /** @param[in] id   A node id. @return The NodeRegistry type it was added with; empty if there is none. */
    [[nodiscard]] std::string type(std::string_view id) const;

    /** @return The connections in the order they were made. */
    [[nodiscard]] const std::vector<Edge>& edges() const;

private:
    struct Entry
    {
        std::string id;
        std::shared_ptr<Node> node;
        JSONObject attributes;
        std::string type;
    };

    std::vector<Entry> m_nodes;
    std::vector<Edge> m_edges;
};

//=============================================================================================================
/**
 * @brief How a graph is compiled.
 *
 * @snippet ex_engine/main.cpp engine_run
 *
 * @since 3.0.0
 */
struct CompileOptions
{
    Eigen::Index block_size = 100;          /**< Most samples per block; every buffer is allocated for it. */
    const CompiledGraph* running = nullptr; /**< A graph that runs now: its nodes must not be prepared again. */
};

//=============================================================================================================
/**
 * A validated, ordered graph whose nodes are prepared and whose buffers are allocated: one buffer per output
 * port, as long as the longest block. acquire() waits for the next block of the source and process() runs it
 * through every node in order. A node that fails a block has its outputs zeroed and its error counted; the other
 * nodes go on.
 *
 * A node that is already prepared for the same inputs and block length (because it runs in another compiled
 * graph) is not prepared again, so it keeps its state: this is how BlockExecutor::swap() carries state over.
 * Preparing a node again while another graph runs it would race with its process(); with CompileOptions::running
 * set to that graph, compile() refuses instead.
 *
 * @brief A graph compiled into a fixed schedule with preallocated buffers; runs one block per process().
 *
 * @snippet ex_engine/main.cpp engine_graph
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT CompiledGraph
{
public:
    //=========================================================================================================
    /**
     * Validates, orders and prepares a graph and allocates its buffers.
     *
     * @param[in] graph     The graph.
     * @param[in] options   Block length.
     *
     * @return The compiled graph, or InvalidGraph (structure, or a node of options.running that would have to be
     *         prepared again), InvalidParameter (block length) or the error of a node's prepare(), with the node's id
     *         in the message.
     */
    [[nodiscard]] static EngineExpected<std::shared_ptr<CompiledGraph>> compile(const NodeGraph& graph, const CompileOptions& options = {});

    ~CompiledGraph();
    CompiledGraph(const CompiledGraph&) = delete;
    CompiledGraph& operator=(const CompiledGraph&) = delete;

    //=========================================================================================================
    /**
     * Makes the source's next block ready: waits for it (a stream) or reads it (a recording).
     *
     * @param[in] timeout   Longest wait.
     *
     * @return Nothing when a block is ready, else Timeout, EndOfStream or Source.
     */
    BlockResult acquire(std::chrono::nanoseconds timeout) noexcept;

    //=========================================================================================================
    /**
     * Runs the block acquire() made ready through every node in order. Allocates nothing.
     *
     * @return Nothing, or the code of the first node that failed; every node ran.
     */
    BlockResult process() noexcept MNE_NONBLOCKING;

    /** @return The source node. */
    [[nodiscard]] SourceNode& source() const noexcept;

    /** @param[in] id   A node id. @return The node, or nullptr if there is none. */
    [[nodiscard]] std::shared_ptr<Node> node(std::string_view id) const;

    /** @param[in] id   A node id. @return The node as @p T, or nullptr if there is none or it is no @p T. */
    template<class T>
    [[nodiscard]] std::shared_ptr<T> node_as(std::string_view id) const
    {
        return std::dynamic_pointer_cast<T>(node(id));
    }

    /** @param[in] id   A node id. @return The attributes it was created from; empty if there is none. */
    [[nodiscard]] const JSONObject& attributes(std::string_view id) const;

    /** @param[in] id   A node id. @return The NodeRegistry type it was created as; empty if there is none. */
    [[nodiscard]] std::string type(std::string_view id) const;

    /** @return The node ids in the order they run; the source first. */
    [[nodiscard]] const StringList& order() const noexcept;

    /** @return Most samples per block. */
    [[nodiscard]] Eigen::Index block_size() const noexcept;

    /** @return Whether the process() of every node allocates nothing (NodeSpec::allocation_free). */
    [[nodiscard]] bool allocation_free() const noexcept;

    //=========================================================================================================
    /**
     * @param[in] id     A node id.
     * @param[in] port   One of its output ports; empty for its only one.
     *
     * @return What flows through the port; empty if there is no such port.
     */
    [[nodiscard]] SignalInfo signal(std::string_view id, std::string_view port = {}) const;

    //=========================================================================================================
    /**
     * @param[in] id     A node id.
     * @param[in] port   One of its output ports; empty for its only one.
     *
     * @return The port's last block; empty if there is no such port or no block ran yet. Read it on the thread
     *         that runs the graph.
     */
    [[nodiscard]] BlockView output(std::string_view id, std::string_view port = {}) const;

    /** @param[in] id   A node id. @return Blocks the node failed. */
    [[nodiscard]] std::uint64_t errors(std::string_view id) const;

    /** @return Blocks processed. */
    [[nodiscard]] std::uint64_t blocks() const noexcept;

private:
    struct Step;
    struct Buffer;

    CompiledGraph();

    [[nodiscard]] std::size_t index_of(std::string_view id) const;
    [[nodiscard]] int buffer_of(std::string_view id, std::string_view port) const;

    StringList m_order;                         /**< Node ids in the order they run. */
    std::vector<std::shared_ptr<Node>> m_nodes; /**< Nodes in that order. */
    std::vector<JSONObject> m_attributes;       /**< Their attributes. */
    StringList m_types;                         /**< Their NodeRegistry types. */
    std::vector<Step> m_steps;                  /**< Per node: its buffers and preallocated views. */
    std::vector<Buffer> m_buffers;              /**< One per output port. */
    std::shared_ptr<SourceNode> m_source;       /**< The source, m_nodes.front(). */
    Eigen::Index m_blockSize = 0;               /**< Most samples per block. */
    bool m_allocationFree = true;               /**< Every node allocates nothing per block. */
    std::uint64_t m_blocks = 0;                 /**< Blocks processed. */
    std::uint64_t m_lastFirstSample = 0;        /**< First sample of the last block. */
    Eigen::Index m_lastSamples = 0;             /**< Samples of the last block. */
};

} // namespace mne

#endif // ENGINE_COMPILED_GRAPH_H
