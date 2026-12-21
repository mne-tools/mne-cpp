//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     engine_api.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Engine definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "engine_api.h"

#include "graph_executor.h"
#include "node_policy.h"
#include "node_registry.h"
#include "operation_registry.h"
#include <mne/acq/stream_timebase.h>
#include <mne/base/thread_pool.h>
#include <mne/core/covariance.h>
#include <mne/core/evoked.h>
#include <mne/core/evoked_set.h>
#include <mne/core/info.h>
#include <mne/mna/mna_file.h>
#include <mne/mna/pipeline_graph.h>
#include <mne/mna/project.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <format>
#include <typeinfo>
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

/** The value of @p any as @p T, held directly or through a shared pointer; nullptr otherwise. */
template<class T>
const T* held(const std::any& any)
{
    if (const auto* value = std::any_cast<T>(&any)) {
        return value;
    }
    if (const auto* shared = std::any_cast<std::shared_ptr<T>>(&any)) {
        return shared->get();
    }
    if (const auto* shared = std::any_cast<std::shared_ptr<const T>>(&any)) {
        return shared->get();
    }
    return nullptr;
}

void describe_info(JSONObject& summary, const Info& info)
{
    summary.insert("channels", static_cast<int>(info.chs.size()));
    summary.insert("sfreq", info.sfreq);
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS CompiledSetup
//=============================================================================================================

BlockView CompiledSetup::output(std::string_view output_name) const
{
    const auto it = std::ranges::find(outputs, output_name, &SetupOutput::name);
    if (it == outputs.end() || !graph) {
        return {};
    }
    return graph->output(it->node, it->port);
}

//=============================================================================================================

EngineExpected<RunStats> CompiledSetup::run() const
{
    if (!graph) {
        return engine_error(EngineErrorCode::InvalidGraph, "the setup has no compiled graph");
    }
    return BlockExecutor(graph).run(run_options);
}

//=============================================================================================================
// DEFINE MEMBER METHODS Engine
//=============================================================================================================

Engine::Engine()
: Engine(OperationRegistry::instance(), NodeRegistry::instance())
{
}

//=============================================================================================================

Engine::Engine(const OperationRegistry& operations, const NodeRegistry& nodes)
: m_operations(operations)
, m_nodes(nodes)
{
}

//=============================================================================================================

DataHandle Engine::put(std::string name, std::any value)
{
    DataHandle handle{name};
    m_data.insert_or_assign(std::move(name), std::move(value));
    return handle;
}

//=============================================================================================================

const std::any* Engine::get(const DataHandle& handle) const
{
    const auto it = m_data.find(handle.name);
    return it == m_data.end() ? nullptr : &it->second;
}

//=============================================================================================================

bool Engine::release(const DataHandle& handle)
{
    return m_data.erase(handle.name) > 0;
}

//=============================================================================================================

std::vector<DataHandle> Engine::handles() const
{
    std::vector<DataHandle> handles;
    handles.reserve(m_data.size());
    for (const auto& [name, value] : m_data) {
        handles.push_back({name});
    }
    return handles;
}

//=============================================================================================================

EngineExpected<JSONObject> Engine::inspect(const DataHandle& handle) const
{
    const std::any* value = get(handle);
    if (!value) {
        return engine_error(EngineErrorCode::UnknownData, std::format("no data named '{}'", handle.name));
    }
    JSONObject summary;
    summary.insert("name", handle.name);
    if (const auto* number = std::any_cast<double>(value)) {
        summary.insert("type", "double");
        summary.insert("value", *number);
    } else if (const auto* integer = std::any_cast<int>(value)) {
        summary.insert("type", "int");
        summary.insert("value", *integer);
    } else if (const auto* flag = std::any_cast<bool>(value)) {
        summary.insert("type", "bool");
        summary.insert("value", *flag);
    } else if (const auto* text = std::any_cast<std::string>(value)) {
        summary.insert("type", "string");
        summary.insert("value", *text);
    } else if (const auto* matrix = held<Eigen::MatrixXd>(*value)) {
        summary.insert("type", "matrix");
        summary.insert("rows", static_cast<std::int64_t>(matrix->rows()));
        summary.insert("cols", static_cast<std::int64_t>(matrix->cols()));
    } else if (const auto* info = held<Info>(*value)) {
        summary.insert("type", "info");
        describe_info(summary, *info);
    } else if (const auto* evoked = held<Evoked>(*value)) {
        summary.insert("type", "evoked");
        describe_info(summary, evoked->info);
        summary.insert("samples", static_cast<std::int64_t>(evoked->data.cols()));
        summary.insert("nave", evoked->nave);
        summary.insert("comment", evoked->comment);
    } else if (const auto* set = held<EvokedSet>(*value)) {
        summary.insert("type", "evoked_set");
        describe_info(summary, set->info);
        summary.insert("conditions", static_cast<int>(set->evoked.size()));
    } else if (const auto* cov = held<Covariance>(*value)) {
        summary.insert("type", "covariance");
        summary.insert("dim", cov->dim);
        summary.insert("nfree", cov->nfree);
    } else {
        summary.insert("type", "other");
        summary.insert("cpp_type", value->type().name());
    }
    return summary;
}

//=============================================================================================================

EngineExpected<CommandResult> Engine::dispatch(const CommandInvocation& invocation)
{
    if (!m_operations.has_op(invocation.command)) {
        return engine_error(EngineErrorCode::UnknownType, std::format("no command '{}' is registered", invocation.command));
    }
    const OperationRegistry::OpFunc& func = m_operations.op_func(invocation.command);
    if (!func) {
        return engine_error(EngineErrorCode::UnknownType, std::format("command '{}' has no implementation", invocation.command));
    }
    const OperationSchema& schema = m_operations.schema(invocation.command);

    CommandInvocation resolved = invocation;
    if (resolved.id.empty()) {
        resolved.id = std::format("{}#{}", invocation.command, ++m_invocations);
    }
    for (const OperationSchemaAttribute& attribute : schema.attributes) {
        if (resolved.parameters.contains(attribute.name)) {
            continue;
        }
        if (!attribute.default_value.is_undefined()) {
            resolved.parameters.insert(attribute.name, attribute.default_value);
        } else if (attribute.required) {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("{} needs the parameter '{}'", invocation.command, attribute.name));
        }
    }
    PortValues inputs;
    for (const OperationSchemaPort& port : schema.input_ports) {
        if (port.required && !resolved.inputs.contains(port.name)) {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("{} needs the input '{}'", invocation.command, port.name));
        }
    }
    for (const auto& [port, handle] : resolved.inputs) {
        const std::any* value = get(handle);
        if (!value) {
            return engine_error(EngineErrorCode::UnknownData, std::format("input '{}' names no data: '{}'", port, handle.name));
        }
        inputs.emplace(port, *value);
    }

    PortValues outputs;
    try {
        outputs = func(inputs, resolved.parameters);
    } catch (const std::exception& e) {
        return engine_error(EngineErrorCode::Failed, std::format("{} failed: {}", invocation.command, e.what()));
    }
    CommandResult result;
    result.id = resolved.id;
    for (auto& [port, value] : outputs) {
        result.outputs.emplace(port, put(std::format("{}/{}", resolved.id, port), std::move(value)));
    }
    m_history.push_back(std::move(resolved));
    m_results.push_back(result);
    return result;
}

//=============================================================================================================

const std::vector<CommandInvocation>& Engine::history() const
{
    return m_history;
}

//=============================================================================================================

PipelineGraph Engine::history_graph() const
{
    PipelineGraph graph;
    for (std::size_t i = 0; i < m_history.size(); ++i) {
        const CommandInvocation& invocation = m_history[i];
        const OperationSchema& schema = m_operations.schema(invocation.command);
        PipelineNode node;
        node.id = invocation.id;
        node.op_type = invocation.command;
        node.attributes = invocation.parameters;
        node.exec_mode = ExecutionMode::Batch;
        for (const auto& [port, handle] : invocation.inputs) {
            PipelinePort input;
            input.name = port;
            input.direction = PortDirection::Input;
            const auto kind = std::ranges::find(schema.input_ports, port, &OperationSchemaPort::name);
            input.data_kind = kind != schema.input_ports.end() ? kind->data_kind : PortDataKind::Custom;
            // An output of an earlier invocation is a connection, anything else a graph input
            for (std::size_t j = 0; j < i && input.source_node_id.empty(); ++j) {
                for (const auto& [output, produced] : m_results[j].outputs) {
                    if (produced == handle) {
                        input.source_node_id = m_results[j].id;
                        input.source_port_name = output;
                    }
                }
            }
            if (input.source_node_id.empty()) {
                input.source_port_name = handle.name; // read from the graph input of the handle's name
            }
            if (input.source_node_id.empty() && std::ranges::find(graph.graph_inputs, handle.name, &PipelinePort::name) == graph.graph_inputs.end()) {
                PipelinePort graphInput;
                graphInput.name = handle.name;
                graphInput.data_kind = input.data_kind;
                graph.graph_inputs.push_back(graphInput);
            }
            node.inputs.push_back(std::move(input));
        }
        for (const auto& [port, handle] : m_results[i].outputs) {
            PipelinePort output;
            output.name = port;
            output.direction = PortDirection::Output;
            const auto kind = std::ranges::find(schema.output_ports, port, &OperationSchemaPort::name);
            output.data_kind = kind != schema.output_ports.end() ? kind->data_kind : PortDataKind::Custom;
            node.outputs.push_back(std::move(output));
        }
        graph.add_node(std::move(node));
    }
    return graph;
}

//=============================================================================================================

EngineExpected<std::shared_ptr<CompiledGraph>> Engine::compile(PipelineGraph graph, const CompileOptions& options, const CompiledGraph* running) const
{
    return GraphExecutor::compile_stream(graph, options, running, m_nodes);
}

//=============================================================================================================

void Engine::set_safety_handler(SafetyHandler handler, void* context) noexcept
{
    m_safetyHandler = handler;
    m_safetyContext = context;
}

//=============================================================================================================

const OperationRegistry& Engine::operations() const
{
    return m_operations;
}

//=============================================================================================================

const NodeRegistry& Engine::nodes() const
{
    return m_nodes;
}

//=============================================================================================================

EngineExpected<CompiledSetup> Engine::load_setup(const EngineSetup& setup, const CompiledGraph* running) const
{
    const SetupExecution& execution = setup.execution;
    if (execution.block_size <= 0 || execution.threads < 0 || execution.lanes < 0 || execution.team_size < 0 || execution.block_budget_us < 0.0 ||
        execution.overload_blocks < 1 || execution.recovery_blocks < 1 || execution.timeout_ms < 0.0 || execution.max_blocks < 0) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("setup '{}': an execution setting is out of range", setup.name));
    }

    // The sources become source nodes in front of the graph
    PipelineGraph graph;
    std::string reference;
    for (const SetupSource& source : setup.sources) {
        if (graph.has_node(source.id) || setup.graph.has_node(source.id)) {
            return engine_error(EngineErrorCode::InvalidGraph, std::format("setup '{}': node id '{}' is used twice", setup.name, source.id));
        }
        if (source.reference) {
            if (!reference.empty()) {
                return engine_error(EngineErrorCode::InvalidGraph, std::format("setup '{}': '{}' and '{}' are both the reference", setup.name, reference, source.id));
            }
            reference = source.id;
        }
        PipelineNode node;
        node.id = source.id;
        node.op_type = source.type;
        node.attributes = source.attributes;
        node.exec_mode = ExecutionMode::Stream;
        PipelinePort out;
        out.name = "out";
        out.direction = PortDirection::Output;
        out.data_kind = PortDataKind::RealTimeStream;
        node.outputs.push_back(std::move(out));
        graph.add_node(std::move(node));
    }
    for (const PipelineNode& node : setup.graph.nodes()) {
        graph.add_node(node);
    }
    graph.graph_inputs = setup.graph.graph_inputs;
    graph.graph_outputs = setup.graph.graph_outputs;
    graph.param_tree = setup.graph.param_tree;

    auto instantiated = GraphExecutor::instantiate_stream(graph, running, m_nodes);
    if (!instantiated) {
        return engine_error(instantiated.error().code, std::format("setup '{}': {}", setup.name, instantiated.error().message));
    }
    NodeGraph& nodes = *instantiated;
    for (const std::string& id : setup.policies.keys()) {
        if (!nodes.node(id)) {
            return engine_error(EngineErrorCode::InvalidGraph, std::format("setup '{}': a policy names the unknown node '{}'", setup.name, id));
        }
        auto policy = node_policy_from_json(setup.policies[id].to_object());
        if (!policy) {
            return engine_error(policy.error().code, std::format("setup '{}', node '{}': {}", setup.name, id, policy.error().message));
        }
        nodes.set_policy(id, *policy);
    }
    for (const SetupSource& source : setup.sources) {
        if (!source.clock_domain.empty()) {
            nodes.set_clock(source.id, SourceClock{.domain = clock_domain_id(source.clock_domain), .ticks_per_second = source.ticks_per_second, .ticks_per_sample = source.ticks_per_sample, .origin_tick = source.origin_tick, .phase_locked = true});
        }
    }

    auto safety = safety_policy_from_json(setup.safety);
    if (!safety) {
        return engine_error(safety.error().code, std::format("setup '{}', safety: {}", setup.name, safety.error().message));
    }

    CompileOptions options;
    options.block_size = static_cast<Eigen::Index>(execution.block_size);
    options.running = running;
    options.reference = reference;
    options.safety = *safety;
    options.timing = execution.timing;
    options.safety.handler = m_safetyHandler;
    options.safety.handler_context = m_safetyContext;
    // The application reads the setup's outputs; an output nobody reads may be left unwritten
    options.read_outputs.emplace();
    for (const SetupOutput& output : setup.outputs) {
        options.read_outputs->emplace_back(output.node, output.port);
    }
    if (execution.parallel) {
        options.pool = execution.threads > 0 ? std::make_shared<ThreadPool>(static_cast<std::size_t>(execution.threads))
                                             : std::shared_ptr<ThreadPool>(std::shared_ptr<ThreadPool>(), &ThreadPool::global());
        options.lanes = static_cast<std::size_t>(execution.lanes);
        options.team_size = static_cast<std::size_t>(execution.team_size);
    }
    auto compiled = CompiledGraph::compile(nodes, options);
    if (!compiled) {
        return engine_error(compiled.error().code, std::format("setup '{}': {}", setup.name, compiled.error().message));
    }
    for (const SetupOutput& output : setup.outputs) {
        if (!(*compiled)->node(output.node)) {
            return engine_error(EngineErrorCode::InvalidGraph, std::format("setup '{}': output '{}' names the unknown node '{}'", setup.name, output.name, output.node));
        }
    }

    CompiledSetup result;
    result.name = setup.name;
    result.graph = std::move(*compiled);
    result.outputs = setup.outputs;
    result.run_options.timeout = std::chrono::nanoseconds(std::llround(execution.timeout_ms * 1e6));
    result.run_options.max_blocks = static_cast<std::uint64_t>(execution.max_blocks);
    result.run_options.block_budget = std::chrono::nanoseconds(std::llround(execution.block_budget_us * 1e3));
    result.run_options.overload_blocks = static_cast<std::uint32_t>(execution.overload_blocks);
    result.run_options.recovery_blocks = static_cast<std::uint32_t>(execution.recovery_blocks);
    return result;
}

//=============================================================================================================

EngineExpected<CompiledSetup> Engine::load_setup(const std::filesystem::path& file, std::string_view name) const
{
    auto project = MnaFile::read(file);
    if (!project) {
        return engine_error(EngineErrorCode::Source, std::format("cannot read {}: {}", file.string(), project.error().what()));
    }
    const auto it = name.empty() ? project->setups.begin() : std::ranges::find(project->setups, name, &EngineSetup::name);
    if (it == project->setups.end()) {
        return engine_error(EngineErrorCode::UnknownData, name.empty() ? std::format("{} holds no setup", file.string()) : std::format("{} holds no setup named '{}'", file.string(), name));
    }
    return load_setup(*it, nullptr);
}
