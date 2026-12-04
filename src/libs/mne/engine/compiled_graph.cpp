//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     compiled_graph.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    NodeGraph and CompiledGraph definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "compiled_graph.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <format>
#include <iterator>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

const JSONObject& no_attributes()
{
    static const JSONObject empty;
    return empty;
}

/** Index of @p name in @p ports; the only port if @p name is empty; -1 if there is none. */
int port_index(const std::vector<std::string>& ports, std::string_view name)
{
    if (name.empty()) {
        return ports.size() == 1 ? 0 : -1;
    }
    const auto it = std::ranges::find(ports, name);
    return it == ports.end() ? -1 : static_cast<int>(std::distance(ports.begin(), it));
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS NodeGraph
//=============================================================================================================

NodeGraph& NodeGraph::add(std::string id, std::shared_ptr<Node> node, JSONObject attributes, std::string type)
{
    m_nodes.push_back({std::move(id), std::move(node), std::move(attributes), std::move(type)});
    return *this;
}

//=============================================================================================================

NodeGraph& NodeGraph::connect(std::string_view from, std::string_view output, std::string_view to, std::string_view input)
{
    m_edges.push_back({std::string(from), std::string(output), std::string(to), std::string(input)});
    return *this;
}

//=============================================================================================================

NodeGraph& NodeGraph::connect(std::string_view from, std::string_view to)
{
    return connect(from, {}, to, {});
}

//=============================================================================================================

StringList NodeGraph::ids() const
{
    StringList ids;
    ids.reserve(m_nodes.size());
    for (const Entry& entry : m_nodes) {
        ids.push_back(entry.id);
    }
    return ids;
}

//=============================================================================================================

std::shared_ptr<Node> NodeGraph::node(std::string_view id) const
{
    const auto it = std::ranges::find(m_nodes, id, &Entry::id);
    return it == m_nodes.end() ? nullptr : it->node;
}

//=============================================================================================================

const JSONObject& NodeGraph::attributes(std::string_view id) const
{
    const auto it = std::ranges::find(m_nodes, id, &Entry::id);
    return it == m_nodes.end() ? no_attributes() : it->attributes;
}

//=============================================================================================================

std::string NodeGraph::type(std::string_view id) const
{
    const auto it = std::ranges::find(m_nodes, id, &Entry::id);
    return it == m_nodes.end() ? std::string() : it->type;
}

//=============================================================================================================

const std::vector<NodeGraph::Edge>& NodeGraph::edges() const
{
    return m_edges;
}

//=============================================================================================================
// DEFINE MEMBER METHODS CompiledGraph
//=============================================================================================================

/** The output buffer of one port, allocated for the longest block. */
struct CompiledGraph::Buffer
{
    std::size_t node = 0;
    int port = 0;
    SignalInfo signal;
    Eigen::MatrixXd data;
};

/** One node of the schedule: the buffers it reads and writes and its views on them. */
struct CompiledGraph::Step
{
    std::vector<int> inputs;  /**< Buffer per input port. */
    std::vector<int> outputs; /**< Buffer per output port. */
    std::vector<BlockView> inputViews;
    std::vector<BlockWriteView> outputViews;
    std::uint64_t errors = 0;
};

//=============================================================================================================

CompiledGraph::CompiledGraph() = default;

//=============================================================================================================

CompiledGraph::~CompiledGraph() = default;

//=============================================================================================================

EngineExpected<std::shared_ptr<CompiledGraph>> CompiledGraph::compile(const NodeGraph& graph, const CompileOptions& options)
{
    if (options.block_size <= 0) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("block size {} is not positive", options.block_size));
    }
    const StringList ids = graph.ids();
    const std::size_t count = ids.size();
    std::vector<std::shared_ptr<Node>> nodes(count);
    std::vector<NodeSpec> specs(count);
    for (std::size_t i = 0; i < count; ++i) {
        if (std::count(ids.begin(), ids.end(), ids[i]) > 1) {
            return engine_error(EngineErrorCode::InvalidGraph, std::format("node id '{}' is used twice", ids[i]));
        }
        nodes[i] = graph.node(ids[i]);
        if (!nodes[i]) {
            return engine_error(EngineErrorCode::InvalidGraph, std::format("node '{}' is null", ids[i]));
        }
        specs[i] = nodes[i]->spec();
    }

    // Resolve every connection to (node, port) pairs; each input is connected exactly once
    struct Link
    {
        std::size_t from = 0;
        int output = -1;
    };
    std::vector<std::vector<Link>> links(count);
    std::vector<std::vector<bool>> connected(count);
    for (std::size_t i = 0; i < count; ++i) {
        links[i].resize(specs[i].inputs.size());
        connected[i].assign(specs[i].inputs.size(), false);
    }
    const auto find = [&ids](std::string_view id) {
        return static_cast<std::size_t>(std::distance(ids.begin(), std::ranges::find(ids, id)));
    };
    for (const NodeGraph::Edge& edge : graph.edges()) {
        const std::size_t from = find(edge.from);
        const std::size_t to = find(edge.to);
        if (from == count || to == count) {
            return engine_error(EngineErrorCode::InvalidGraph, std::format("connection {} -> {} names an unknown node", edge.from, edge.to));
        }
        const int output = port_index(specs[from].outputs, edge.output);
        const int input = port_index(specs[to].inputs, edge.input);
        if (output < 0 || input < 0) {
            return engine_error(EngineErrorCode::InvalidGraph, std::format("connection {}.{} -> {}.{} names an unknown port", edge.from, edge.output.empty() ? "<only output>" : edge.output, edge.to, edge.input.empty() ? "<only input>" : edge.input));
        }
        if (connected[to][static_cast<std::size_t>(input)]) {
            return engine_error(EngineErrorCode::InvalidGraph, std::format("input {}.{} is connected twice", edge.to, specs[to].inputs[static_cast<std::size_t>(input)]));
        }
        connected[to][static_cast<std::size_t>(input)] = true;
        links[to][static_cast<std::size_t>(input)] = {from, output};
    }

    std::shared_ptr<SourceNode> source;
    for (std::size_t i = 0; i < count; ++i) {
        for (std::size_t p = 0; p < connected[i].size(); ++p) {
            if (!connected[i][p]) {
                return engine_error(EngineErrorCode::InvalidGraph, std::format("input {}.{} is not connected", ids[i], specs[i].inputs[p]));
            }
        }
        if (!specs[i].inputs.empty()) {
            continue;
        }
        auto candidate = std::dynamic_pointer_cast<SourceNode>(nodes[i]);
        if (!candidate) {
            return engine_error(EngineErrorCode::InvalidGraph, std::format("node '{}' has no inputs but is no source", ids[i]));
        }
        if (source) {
            return engine_error(EngineErrorCode::InvalidGraph, "a graph has one source; parallel chains of several sources come with T14.4b");
        }
        source = std::move(candidate);
    }
    if (!source) {
        return engine_error(EngineErrorCode::InvalidGraph, "the graph has no source");
    }

    // Kahn's algorithm; among ready nodes the one added first runs first
    std::vector<std::size_t> pending(count);
    std::vector<std::vector<std::size_t>> readers(count);
    for (std::size_t i = 0; i < count; ++i) {
        pending[i] = links[i].size();
        for (const Link& link : links[i]) {
            readers[link.from].push_back(i);
        }
    }
    std::vector<std::size_t> order;
    std::vector<bool> done(count, false);
    while (order.size() < count) {
        std::size_t next = count;
        for (std::size_t i = 0; i < count && next == count; ++i) {
            if (!done[i] && pending[i] == 0) {
                next = i;
            }
        }
        if (next == count) {
            return engine_error(EngineErrorCode::InvalidGraph, "the graph has a cycle");
        }
        done[next] = true;
        order.push_back(next);
        for (const std::size_t reader : readers[next]) {
            --pending[reader];
        }
    }

    auto compiled = std::shared_ptr<CompiledGraph>(new CompiledGraph());
    compiled->m_blockSize = options.block_size;
    compiled->m_source = source;
    compiled->m_steps.resize(count);
    std::vector<std::size_t> position(count);
    for (std::size_t k = 0; k < count; ++k) {
        position[order[k]] = k;
    }

    // Prepare in order: each node sees the outputs of the nodes it reads from
    for (std::size_t k = 0; k < count; ++k) {
        const std::size_t i = order[k];
        Node& node = *nodes[i];
        Step& step = compiled->m_steps[k];
        std::vector<SignalInfo> inputs;
        for (const Link& link : links[i]) {
            const Step& producer = compiled->m_steps[position[link.from]];
            const int buffer = producer.outputs[static_cast<std::size_t>(link.output)];
            inputs.push_back(compiled->m_buffers[static_cast<std::size_t>(buffer)].signal);
            step.inputs.push_back(buffer);
        }
        std::vector<SignalInfo> outputs;
        if (node.m_preparedSamples == options.block_size && node.m_preparedInputs == inputs) {
            outputs = node.m_preparedOutputs; // shared with another compiled graph: keeps its state
        } else {
            if (options.running && options.running->index_of(ids[i]) < options.running->m_nodes.size() &&
                options.running->m_nodes[options.running->index_of(ids[i])] == nodes[i]) {
                return engine_error(EngineErrorCode::InvalidGraph, std::format("node '{}' runs in the running graph with other inputs or another block "
                                                                               "size; a swapped-in graph needs a new instance of it",
                                                                               ids[i]));
            }
            auto prepared = node.prepare(inputs, options.block_size);
            if (!prepared) {
                return engine_error(prepared.error().code, std::format("node '{}': {}", ids[i], prepared.error().message));
            }
            outputs = std::move(*prepared);
            if (outputs.size() != specs[i].outputs.size()) {
                return engine_error(EngineErrorCode::Failed, std::format("node '{}' prepared {} outputs for {} ports", ids[i], outputs.size(), specs[i].outputs.size()));
            }
            node.m_preparedInputs = inputs;
            node.m_preparedOutputs = outputs;
            node.m_preparedSamples = options.block_size;
        }
        for (std::size_t p = 0; p < outputs.size(); ++p) {
            if (outputs[p].channels < 0) {
                return engine_error(EngineErrorCode::Failed, std::format("node '{}' prepared a negative channel count", ids[i]));
            }
            step.outputs.push_back(static_cast<int>(compiled->m_buffers.size()));
            compiled->m_buffers.push_back({k, static_cast<int>(p), outputs[p], Eigen::MatrixXd::Zero(outputs[p].channels, options.block_size)});
        }
        step.inputViews.resize(step.inputs.size());
        step.outputViews.resize(step.outputs.size());
        compiled->m_order.push_back(ids[i]);
        compiled->m_nodes.push_back(nodes[i]);
        compiled->m_attributes.push_back(graph.attributes(ids[i]));
        compiled->m_types.push_back(graph.type(ids[i]));
        compiled->m_allocationFree = compiled->m_allocationFree && specs[i].allocation_free;
    }
    return compiled;
}

//=============================================================================================================

BlockResult CompiledGraph::acquire(std::chrono::nanoseconds timeout) noexcept
{
    return m_source->acquire(timeout);
}

//=============================================================================================================

BlockResult CompiledGraph::process() noexcept MNE_NONBLOCKING
{
    const Eigen::Index samples = std::min(m_source->acquired_samples(), m_blockSize);
    const std::uint64_t first = m_source->acquired_first_sample();
    BlockResult result;
    for (std::size_t k = 0; k < m_steps.size(); ++k) {
        Step& step = m_steps[k];
        for (std::size_t p = 0; p < step.inputs.size(); ++p) {
            Buffer& buffer = m_buffers[static_cast<std::size_t>(step.inputs[p])];
            step.inputViews[p] = BlockView(buffer.data.data(), buffer.data.rows(), samples, first, buffer.signal.sfreq);
        }
        for (std::size_t p = 0; p < step.outputs.size(); ++p) {
            Buffer& buffer = m_buffers[static_cast<std::size_t>(step.outputs[p])];
            step.outputViews[p] = BlockWriteView(buffer.data.data(), buffer.data.rows(), samples, first, buffer.signal.sfreq);
        }
        const BlockResult done = m_nodes[k]->process(step.inputViews, step.outputViews);
        if (!done) {
            ++step.errors;
            for (const BlockWriteView& output : step.outputViews) {
                output.data().setZero();
            }
            if (result) {
                result = done;
            }
        }
    }
    ++m_blocks;
    m_lastFirstSample = first;
    m_lastSamples = samples;
    return result;
}

//=============================================================================================================

SourceNode& CompiledGraph::source() const noexcept
{
    return *m_source;
}

//=============================================================================================================

std::size_t CompiledGraph::index_of(std::string_view id) const
{
    return static_cast<std::size_t>(std::distance(m_order.begin(), std::ranges::find(m_order, id)));
}

//=============================================================================================================

std::shared_ptr<Node> CompiledGraph::node(std::string_view id) const
{
    const std::size_t k = index_of(id);
    return k < m_nodes.size() ? m_nodes[k] : nullptr;
}

//=============================================================================================================

const JSONObject& CompiledGraph::attributes(std::string_view id) const
{
    const std::size_t k = index_of(id);
    return k < m_attributes.size() ? m_attributes[k] : no_attributes();
}

//=============================================================================================================

std::string CompiledGraph::type(std::string_view id) const
{
    const std::size_t k = index_of(id);
    return k < m_types.size() ? m_types[k] : std::string();
}

//=============================================================================================================

const StringList& CompiledGraph::order() const noexcept
{
    return m_order;
}

//=============================================================================================================

Eigen::Index CompiledGraph::block_size() const noexcept
{
    return m_blockSize;
}

//=============================================================================================================

bool CompiledGraph::allocation_free() const noexcept
{
    return m_allocationFree;
}

//=============================================================================================================

int CompiledGraph::buffer_of(std::string_view id, std::string_view port) const
{
    const std::size_t k = index_of(id);
    if (k >= m_nodes.size()) {
        return -1;
    }
    const int p = port_index(m_nodes[k]->spec().outputs, port);
    return p < 0 ? -1 : m_steps[k].outputs[static_cast<std::size_t>(p)];
}

//=============================================================================================================

SignalInfo CompiledGraph::signal(std::string_view id, std::string_view port) const
{
    const int buffer = buffer_of(id, port);
    return buffer < 0 ? SignalInfo{} : m_buffers[static_cast<std::size_t>(buffer)].signal;
}

//=============================================================================================================

BlockView CompiledGraph::output(std::string_view id, std::string_view port) const
{
    const int buffer = buffer_of(id, port);
    if (buffer < 0 || m_blocks == 0) {
        return {};
    }
    const Buffer& b = m_buffers[static_cast<std::size_t>(buffer)];
    return {b.data.data(), b.data.rows(), m_lastSamples, m_lastFirstSample, b.signal.sfreq};
}

//=============================================================================================================

std::uint64_t CompiledGraph::errors(std::string_view id) const
{
    const std::size_t k = index_of(id);
    return k < m_steps.size() ? m_steps[k].errors : 0;
}

//=============================================================================================================

std::uint64_t CompiledGraph::blocks() const noexcept
{
    return m_blocks;
}
