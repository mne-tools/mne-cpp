//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     command_registry.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    CommandRegistry definitions and its adapters for operations, device controls and node parameters.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "command_registry.h"

#include "block_executor.h"
#include "command_schema.h"
#include "compiled_graph.h"
#include "engine_api.h"
#include "operation_registry.h"
#include "operation_schema.h"
#include <mne/acq/acquisition_device.h>
#include <mne/acq/device_control.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <format>
#include <iterator>
#include <utility>
#include <variant>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

CommandError make_error(std::string code, std::string message, std::string hint = {})
{
    return CommandError{.code = std::move(code), .message = std::move(message), .hint = std::move(hint)};
}

/** A parameters schema: an object of @p properties, with @p required, nothing else. */
JSONObject object_schema(JSONObject properties, const std::vector<std::string>& required = {})
{
    JSONObject schema{{"type", "object"}, {"properties", std::move(properties)}, {"additionalProperties", false}};
    if (!required.empty()) {
        schema.insert("required", JSONArray::from_string_list(required));
    }
    return schema;
}

/** The schema of "at": "now" or a sample index. */
JSONObject at_schema()
{
    return JSONObject{{"type", JSONArray{"string", "integer"}},
                      {"minimum", 0},
                      {"description", "When the change takes effect: \"now\" (the next block) or the earliest sample index."},
                      {"default", "now"}};
}

//=============================================================================================================
// Device controls

/** The JSON Schema of a value of a device control. */
JSONObject control_schema(ControlValueType type, const DeviceControlInfo* info)
{
    JSONObject schema;
    switch (type) {
        case ControlValueType::None:
            schema.insert("type", "null");
            break;
        case ControlValueType::Bool:
            schema.insert("type", "boolean");
            break;
        case ControlValueType::Int:
            schema.insert("type", "integer");
            break;
        case ControlValueType::Double:
            schema.insert("type", "number");
            break;
        case ControlValueType::String:
            schema.insert("type", "string");
            break;
        case ControlValueType::Enum:
            schema.insert("type", "string");
            if (info != nullptr) {
                schema.insert("enum", JSONArray::from_string_list(info->options));
            }
            break;
    }
    if (info != nullptr && (type == ControlValueType::Int || type == ControlValueType::Double)) {
        if (std::isfinite(info->minimum)) {
            schema.insert("minimum", info->minimum);
        }
        if (std::isfinite(info->maximum)) {
            schema.insert("maximum", info->maximum);
        }
    }
    if (info != nullptr && !info->unit.empty()) {
        schema.insert("x-unit", info->unit);
    }
    return schema;
}

JSONValue control_to_json(const ControlValue& value)
{
    return std::visit(
        [](const auto& v) -> JSONValue {
            using V = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<V, std::monostate>) {
                return JSONValue(nullptr);
            } else {
                return JSONValue(v);
            }
        },
        value);
}

ControlValue control_from_json(const JSONValue& value, ControlValueType type)
{
    switch (type) {
        case ControlValueType::Bool:
            return value.to_bool();
        case ControlValueType::Int:
            return static_cast<std::int64_t>(std::llround(value.to_double()));
        case ControlValueType::Double:
            return value.to_double();
        case ControlValueType::String:
        case ControlValueType::Enum:
            return value.to_std_string();
        case ControlValueType::None:
            break;
    }
    return std::monostate{};
}

std::string when_of(std::uint8_t when)
{
    if ((when & ControlWhenAlways) == ControlWhenAlways) {
        return {};
    }
    std::vector<std::string> states;
    if ((when & ControlWhenOpened) != 0) {
        states.emplace_back("opened");
    }
    if ((when & ControlWhenRunning) != 0) {
        states.emplace_back("running");
    }
    if ((when & ControlWhenStopped) != 0) {
        states.emplace_back("stopped");
    }
    std::string joined;
    for (const std::string& state : states) {
        joined += (joined.empty() ? "" : "|") + state;
    }
    return joined;
}

CommandError device_error(const StreamError& error)
{
    return make_error("device_error", error.text(), "Check the device's state and the control's range in its description.");
}

CommandEntry device_entry(const std::string& device, const DeviceControlInfo& info, const std::weak_ptr<AcquisitionDevice>& weak)
{
    CommandEntry entry;
    entry.id = std::format("devices/{}/{}", device, info.id);
    entry.label = info.label.empty() ? info.id : info.label;
    entry.group = info.group;
    entry.description = info.description;
    entry.when = when_of(info.when);
    entry.source = "device";
    entry.apply = info.changesStreamInfo ? ParameterApply::BlockBoundary : ParameterApply::Immediate;
    const std::string id = info.id;
    const auto gone = [device]() {
        return make_error("gone", std::format("the device '{}' is closed", device), "Open the device again.");
    };
    switch (info.kind) {
        case DeviceControlKind::Parameter: {
            entry.kind = CommandKind::Parameter;
            entry.effects = info.writable ? EffectConfigure : EffectObserve;
            JSONObject properties;
            if (info.writable) {
                properties.insert("value", control_schema(info.type, &info));
            }
            entry.params = object_schema(properties);
            entry.result = object_schema(JSONObject{{"value", control_schema(info.type, &info)}}, {"value"});
            const ControlValueType type = info.type;
            entry.handler = [weak, id, type, gone](const JSONObject& params) -> CommandOutcome {
                const std::shared_ptr<AcquisitionDevice> opened = weak.lock();
                if (!opened) {
                    return std::unexpected(gone());
                }
                if (params.contains("value")) {
                    const StreamError written = opened->write(id, control_from_json(params["value"], type));
                    if (!written.ok()) {
                        return std::unexpected(device_error(written));
                    }
                }
                auto value = opened->read(id);
                if (!value) {
                    return std::unexpected(device_error(value.error()));
                }
                return JSONValue(JSONObject{{"value", control_to_json(*value)}});
            };
            break;
        }
        case DeviceControlKind::Command: {
            entry.kind = CommandKind::Command;
            entry.effects = EffectConfigure;
            JSONArray prefix;
            for (const ControlValueType argument : info.arguments) {
                prefix.append(control_schema(argument, nullptr));
            }
            const auto count = static_cast<std::int64_t>(info.arguments.size());
            JSONObject arguments{{"type", "array"}, {"prefixItems", prefix}, {"minItems", count}, {"maxItems", count}};
            entry.params = info.arguments.empty() ? object_schema(JSONObject()) : object_schema(JSONObject{{"arguments", arguments}}, {"arguments"});
            entry.result = object_schema(JSONObject{{"value", control_schema(info.type, &info)}}, {"value"});
            const std::vector<ControlValueType> types = info.arguments;
            entry.handler = [weak, id, types, gone](const JSONObject& params) -> CommandOutcome {
                const std::shared_ptr<AcquisitionDevice> opened = weak.lock();
                if (!opened) {
                    return std::unexpected(gone());
                }
                std::vector<ControlValue> values;
                values.reserve(types.size());
                const JSONArray given = params["arguments"].to_array(JSONArray());
                for (std::size_t i = 0; i < types.size() && i < given.size(); ++i) {
                    values.push_back(control_from_json(given[i], types[i]));
                }
                auto value = opened->invoke(id, values);
                if (!value) {
                    return std::unexpected(device_error(value.error()));
                }
                return JSONValue(JSONObject{{"value", control_to_json(*value)}});
            };
            break;
        }
        case DeviceControlKind::Status: {
            entry.kind = CommandKind::Status;
            entry.effects = EffectObserve;
            entry.params = object_schema(JSONObject());
            entry.result = object_schema(JSONObject{{"value", control_schema(info.type, &info)}}, {"value"});
            entry.handler = [weak, id, gone](const JSONObject& /*params*/) -> CommandOutcome {
                const std::shared_ptr<AcquisitionDevice> opened = weak.lock();
                if (!opened) {
                    return std::unexpected(gone());
                }
                auto value = opened->read(id);
                if (!value) {
                    return std::unexpected(device_error(value.error()));
                }
                return JSONValue(JSONObject{{"value", control_to_json(*value)}});
            };
            break;
        }
    }
    return entry;
}

//=============================================================================================================
// Operations

JSONObject attribute_schema(const OperationSchemaAttribute& attribute)
{
    JSONObject schema;
    switch (attribute.type) {
        case OperationAttributeType::String:
            schema.insert("type", "string");
            break;
        case OperationAttributeType::Double:
        case OperationAttributeType::Float:
            schema.insert("type", "number");
            break;
        case OperationAttributeType::Int:
            schema.insert("type", "integer");
            break;
        case OperationAttributeType::Bool:
            schema.insert("type", "boolean");
            break;
    }
    if (!attribute.description.empty()) {
        schema.insert("description", attribute.description);
    }
    if (!attribute.default_value.is_undefined() && !attribute.default_value.is_null()) {
        schema.insert("default", attribute.default_value);
    }
    return schema;
}

CommandEntry operation_entry(const OperationSchema& schema, Engine& engine)
{
    CommandEntry entry;
    entry.id = "operations/" + schema.op_type;
    entry.label = schema.op_type;
    entry.group = schema.category;
    entry.description = schema.description;
    entry.kind = CommandKind::Command;
    entry.source = "operation";
    entry.version = schema.version.empty() ? "1" : schema.version;
    entry.binding = schema.binding.empty() ? "internal" : schema.binding;
    entry.effects = entry.binding == "internal" ? EffectObserve : EffectWriteFile;
    JSONObject attributes;
    std::vector<std::string> requiredAttributes;
    for (const OperationSchemaAttribute& attribute : schema.attributes) {
        attributes.insert(attribute.name, attribute_schema(attribute));
        if (attribute.required) {
            requiredAttributes.push_back(attribute.name);
        }
    }
    JSONObject inputs;
    std::vector<std::string> requiredInputs;
    for (const OperationSchemaPort& port : schema.input_ports) {
        inputs.insert(port.name, JSONObject{{"type", "string"}, {"description", "Name of a data handle: " + port.description}});
        if (port.required) {
            requiredInputs.push_back(port.name);
        }
    }
    JSONObject attributeObject = object_schema(attributes, requiredAttributes);
    JSONObject properties{{"attributes", attributeObject},
                          {"inputs", object_schema(inputs, requiredInputs)},
                          {"id", JSONObject{{"type", "string"}, {"description", "Names the outputs: \"<id>/<port>\"."}}}};
    std::vector<std::string> required;
    if (!requiredAttributes.empty()) {
        required.emplace_back("attributes");
    }
    if (!requiredInputs.empty()) {
        required.emplace_back("inputs");
    }
    entry.params = object_schema(properties, required);
    JSONObject outputs;
    for (const OperationSchemaPort& port : schema.output_ports) {
        outputs.insert(port.name, JSONObject{{"type", "string"}});
    }
    entry.result = object_schema(JSONObject{{"id", JSONObject{{"type", "string"}}}, {"outputs", object_schema(outputs)}}, {"id", "outputs"});
    const std::string op = schema.op_type;
    Engine* runner = &engine;
    entry.handler = [runner, op, attributeObject](const JSONObject& params) -> CommandOutcome {
        CommandInvocation invocation;
        invocation.command = op;
        invocation.parameters = apply_schema_defaults(params["attributes"].to_object(JSONObject()), attributeObject);
        invocation.id = params["id"].to_std_string();
        const JSONObject handles = params["inputs"].to_object(JSONObject());
        for (const std::string& port : handles.keys()) {
            invocation.inputs[port] = DataHandle{handles[port].to_std_string()};
        }
        auto dispatched = runner->dispatch(invocation);
        if (!dispatched) {
            return std::unexpected(command_error(dispatched.error()));
        }
        JSONObject produced;
        for (const auto& [port, handle] : dispatched->outputs) {
            produced.insert(port, handle.name);
        }
        return JSONValue(JSONObject{{"id", dispatched->id}, {"outputs", produced}});
    };
    return entry;
}

//=============================================================================================================
// Node parameters

CommandEntry parameter_entry(const std::string& prefix, const std::string& node, const NodeParameterInfo& info, const std::weak_ptr<BlockExecutor>& weak)
{
    CommandEntry entry;
    entry.id = std::format("{}/{}/{}", prefix, node, info.id);
    entry.label = info.label.empty() ? info.id : info.label;
    entry.group = info.group;
    entry.description = info.description;
    entry.kind = CommandKind::Parameter;
    entry.effects = EffectConfigure;
    entry.apply = info.apply;
    entry.source = "pipeline";
    // The default is a user-interface hint here: a missing "value" reads the parameter, it does not reset it
    JSONObject valueSchema = node_parameter_schema(info);
    valueSchema.remove("default");
    JSONObject properties{{"value", valueSchema}};
    if (info.apply == ParameterApply::BlockBoundary) {
        properties.insert("at", at_schema());
    }
    entry.params = object_schema(properties);
    entry.result = object_schema(JSONObject{{"value", valueSchema},
                                            {"ticket", JSONObject{{"type", "integer"}, {"description", "Identifies the change in the commits."}}},
                                            {"apply", JSONObject{{"type", "string"}}}},
                                 {"value"});
    if (info.type == NodeParameterType::Double || info.type == NodeParameterType::Int) {
        JSONObject hints{{"widget", "slider"}};
        if (std::isfinite(info.minimum)) {
            hints.insert("minimum", info.minimum);
        }
        if (std::isfinite(info.maximum)) {
            hints.insert("maximum", info.maximum);
        }
        if (info.step > 0.0) {
            hints.insert("step", info.step);
        }
        entry.ui_hints = hints;
    }
    if (!std::holds_alternative<std::monostate>(info.default_value)) {
        entry.ui_hints.insert("default", parameter_to_json(info.default_value));
    }
    if (!std::holds_alternative<std::monostate>(info.default_value)) {
        entry.examples.push_back(JSONObject{{"value", parameter_to_json(info.default_value)}});
    }
    entry.examples.push_back(JSONObject());
    entry.handler = [weak, node, described = info](const JSONObject& params) -> CommandOutcome {
        const std::shared_ptr<BlockExecutor> executor = weak.lock();
        if (!executor) {
            return std::unexpected(make_error("gone", "the pipeline no longer runs", "Load the setup again."));
        }
        JSONObject result;
        if (params.contains("value")) {
            auto value = parameter_from_json(described, params["value"]);
            if (!value) {
                return std::unexpected(command_error(value.error()));
            }
            std::uint64_t at = CompiledGraph::kNow;
            if (params["at"].is_number()) {
                at = static_cast<std::uint64_t>(std::llround(std::max(0.0, params["at"].to_double())));
            } else if (params["at"].is_string() && params["at"].to_string() != "now") {
                return std::unexpected(make_error("invalid_params", std::format("at = '{}'", params["at"].to_string()), "Use \"now\" or a sample index."));
            }
            auto ticket = executor->set_parameter(node, described.id, *value, at);
            if (!ticket) {
                return std::unexpected(command_error(ticket.error()));
            }
            result.insert("ticket", static_cast<std::int64_t>(*ticket));
            result.insert("apply", std::string(to_string(described.apply)));
        }
        auto value = executor->parameter(node, described.id);
        if (!value) {
            return std::unexpected(command_error(value.error()));
        }
        result.insert("value", parameter_to_json(*value));
        return JSONValue(result);
    };
    return entry;
}

CommandEntry result_entry(const std::string& prefix, const std::string& node, const PublishedResultInfo& info, const std::weak_ptr<BlockExecutor>& weak)
{
    CommandEntry entry;
    entry.id = std::format("{}/{}/results/{}", prefix, node, info.name);
    entry.label = info.name;
    entry.group = "Results";
    entry.description = info.description;
    entry.kind = CommandKind::Status;
    entry.effects = EffectObserve;
    entry.source = "pipeline";
    entry.params = object_schema(JSONObject());
    entry.result = object_schema(JSONObject{{"name", JSONObject{{"type", "string"}}},
                                            {"kind", JSONObject{{"type", "string"}}},
                                            {"version", JSONObject{{"type", "integer"}, {"minimum", 0}}},
                                            {"sample", JSONObject{{"type", "integer"}, {"minimum", 0}}}},
                                 {"name", "kind", "version", "sample"});
    entry.result.insert("additionalProperties", true);
    entry.examples.push_back(JSONObject());
    const std::string name = info.name;
    entry.handler = [weak, node, name](const JSONObject& /*params*/) -> CommandOutcome {
        const std::shared_ptr<BlockExecutor> executor = weak.lock();
        const std::shared_ptr<CompiledGraph> graph = executor ? executor->graph() : nullptr;
        const std::shared_ptr<Node> found = graph ? graph->node(node) : nullptr;
        if (!found) {
            return std::unexpected(make_error("gone", std::format("the pipeline has no node '{}'", node), "Load the setup again."));
        }
        auto summary = found->result_summary(name);
        if (!summary) {
            return std::unexpected(command_error(summary.error()));
        }
        return JSONValue(*summary);
    };
    return entry;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string_view mne::to_string(CommandKind kind) noexcept
{
    switch (kind) {
        case CommandKind::Parameter:
            return "parameter";
        case CommandKind::Command:
            return "command";
        case CommandKind::Status:
            return "status";
        case CommandKind::Instant:
            return "instant";
        case CommandKind::Dialog:
            return "dialog";
        case CommandKind::Interactive:
            return "interactive";
        case CommandKind::Job:
            return "job";
    }
    return "command";
}

//=============================================================================================================

std::vector<std::string> mne::effect_names(std::uint32_t effects)
{
    constexpr std::array<std::pair<CommandEffect, const char*>, 8> kNames{{{EffectObserve, "observe"},
                                                                           {EffectConfigure, "configure"},
                                                                           {EffectAcquire, "acquire"},
                                                                           {EffectRecord, "record"},
                                                                           {EffectStimulate, "stimulate"},
                                                                           {EffectWriteFile, "write_file"},
                                                                           {EffectNetwork, "network"},
                                                                           {EffectConsent, "consent"}}};
    std::vector<std::string> names;
    names.reserve(kNames.size());
    for (const auto& [effect, name] : kNames) {
        if ((effects & effect) != 0) {
            names.emplace_back(name);
        }
    }
    return names;
}

//=============================================================================================================

CommandError mne::command_error(const EngineError& error)
{
    std::string code;
    for (const char c : to_string(error.code)) {
        if (std::isupper(static_cast<unsigned char>(c)) != 0 && !code.empty()) {
            code += '_';
        }
        code += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    // What a client can do about each kind of failure; a command that knows better replaces it
    std::string hint;
    switch (error.code) {
        case EngineErrorCode::Busy:
            hint = "Try again after the next block.";
            break;
        case EngineErrorCode::InvalidParameter:
            hint = "Check the value against the entry's parameter schema and the state it needs.";
            break;
        case EngineErrorCode::UnknownData:
            hint = "List the data handles or nodes that exist.";
            break;
        case EngineErrorCode::InvalidGraph:
            hint = "Check the setup's nodes and their connections: every input connected, no cycle, a source.";
            break;
        case EngineErrorCode::ShapeMismatch:
            hint = "Connect a node whose channels and sampling rate this node takes.";
            break;
        case EngineErrorCode::UnknownType:
            hint = "List the node and command types that are registered.";
            break;
        case EngineErrorCode::NotPrepared:
        case EngineErrorCode::NotReady:
            hint = "Give the node what it still needs (e.g. a noise covariance) or start the setup first.";
            break;
        case EngineErrorCode::Source:
            hint = "Check the device or the file of the source.";
            break;
        case EngineErrorCode::Timeout:
        case EngineErrorCode::EndOfStream:
        case EngineErrorCode::SamplesLost:
            hint = "Check the source: it delivers no more samples, too late or lost some.";
            break;
        case EngineErrorCode::Failed:
            hint = "See the message and the log.";
            break;
    }
    return make_error(std::move(code), error.message, std::move(hint));
}

//=============================================================================================================

EngineExpected<std::size_t> mne::add_operations(CommandRegistry& registry, const OperationRegistry& operations, Engine& engine)
{
    std::vector<CommandEntry> entries;
    for (const std::string& op : operations.registered_ops()) {
        entries.push_back(operation_entry(operations.schema(op), engine));
    }
    const std::size_t count = entries.size();
    auto added = registry.add_all(std::move(entries), true);
    if (!added) {
        return std::unexpected(added.error());
    }
    return count;
}

//=============================================================================================================

EngineExpected<std::size_t> mne::add_device_controls(CommandRegistry& registry, std::string_view device, const std::shared_ptr<AcquisitionDevice>& opened)
{
    if (!opened || device.empty()) {
        return engine_error(EngineErrorCode::InvalidParameter, "device controls need a device and its name");
    }
    std::vector<CommandEntry> entries;
    const std::weak_ptr<AcquisitionDevice> weak = opened;
    for (const DeviceControlInfo& info : opened->controls()) {
        entries.push_back(device_entry(std::string(device), info, weak));
    }
    const std::size_t count = entries.size();
    auto added = registry.add_all(std::move(entries), true);
    if (!added) {
        return std::unexpected(added.error());
    }
    return count;
}

//=============================================================================================================

EngineExpected<std::size_t> mne::add_node_parameters(CommandRegistry& registry, const std::shared_ptr<BlockExecutor>& executor, std::string_view prefix)
{
    const std::shared_ptr<CompiledGraph> graph = executor ? executor->graph() : nullptr;
    if (!graph) {
        return engine_error(EngineErrorCode::InvalidGraph, "node parameters need an executor with a graph");
    }
    std::vector<CommandEntry> entries;
    const std::weak_ptr<BlockExecutor> weak = executor;
    const std::string root(prefix);
    for (const std::string& id : graph->order()) {
        const std::shared_ptr<Node> node = graph->node(id);
        for (const NodeParameterInfo& info : node->parameters()) {
            entries.push_back(parameter_entry(root, id, info, weak));
        }
        for (const PublishedResultInfo& info : node->published_results()) {
            entries.push_back(result_entry(root, id, info, weak));
        }
    }
    const std::size_t count = entries.size();
    auto added = registry.add_all(std::move(entries), true);
    if (!added) {
        return std::unexpected(added.error());
    }
    return count;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

JSONObject CommandError::to_json() const
{
    return JSONObject{{"code", code}, {"message", message}, {"hint", hint}};
}

//=============================================================================================================

JSONObject CommandEntry::to_json() const
{
    JSONArray exampleArray;
    for (const JSONObject& example : examples) {
        exampleArray.append(example);
    }
    return JSONObject{{"id", id},
                      {"label", label},
                      {"group", group},
                      {"menu_path", menu_path},
                      {"default_shortcut", default_shortcut},
                      {"description", description},
                      {"kind", std::string(to_string(kind))},
                      {"params", params.empty() ? object_schema(JSONObject()) : params},
                      {"result", result},
                      {"ui_hints", ui_hints},
                      {"when", when},
                      {"enabled", enabled ? enabled() : true},
                      {"effects", JSONArray::from_string_list(effect_names(effects))},
                      {"apply", std::string(to_string(apply))},
                      {"examples", exampleArray},
                      {"version", version},
                      {"binding", binding},
                      {"source", source},
                      {"invocable", static_cast<bool>(handler)}};
}

//=============================================================================================================

CommandRegistry::CommandRegistry() = default;

//=============================================================================================================

CommandRegistry::~CommandRegistry() = default;

//=============================================================================================================

EngineExpected<void> CommandRegistry::add(CommandEntry entry, bool replace)
{
    std::vector<CommandEntry> entries;
    entries.push_back(std::move(entry));
    return add_all(std::move(entries), replace);
}

//=============================================================================================================

EngineExpected<void> CommandRegistry::add_all(std::vector<CommandEntry> entries, bool replace)
{
    // Checked before the lock: the schemas and examples of every entry, then the ids against the registry
    for (CommandEntry& entry : entries) {
        if (entry.id.empty()) {
            return engine_error(EngineErrorCode::InvalidParameter, "a command entry needs an id");
        }
        if (entry.params.empty()) {
            entry.params = object_schema(JSONObject());
        }
        for (const JSONObject& example : entry.examples) {
            const std::vector<std::string> problems = check_json_schema(example, entry.params);
            if (!problems.empty()) {
                return engine_error(EngineErrorCode::InvalidParameter, std::format("an example of '{}' does not match its parameters: {}", entry.id, problems.front()));
            }
        }
    }
    // The entries the admission withholds are left out, with its answer kept for invoke()
    Admission admission;
    {
        std::lock_guard lock(m_mutex);
        admission = m_admission;
    }
    std::vector<std::pair<std::string, CommandError>> withheld;
    if (admission) {
        std::erase_if(entries, [&admission, &withheld](const CommandEntry& entry) {
            std::optional<CommandError> refusal = admission(entry);
            if (refusal) {
                withheld.emplace_back(entry.id, std::move(*refusal));
            }
            return refusal.has_value();
        });
    }
    std::uint64_t version = 0;
    {
        std::lock_guard lock(m_mutex);
        for (auto& [id, refusal] : withheld) {
            m_withheld.insert_or_assign(std::move(id), std::move(refusal));
        }
        for (std::size_t i = 0; i < entries.size(); ++i) {
            const bool twice = std::any_of(entries.begin(), entries.begin() + static_cast<std::ptrdiff_t>(i), [&entries, i](const CommandEntry& other) {
                return other.id == entries[i].id;
            });
            if (twice || (!replace && m_entries.contains(entries[i].id))) {
                return engine_error(EngineErrorCode::InvalidParameter, std::format("the command id '{}' is taken", entries[i].id));
            }
        }
        if (entries.empty()) {
            return {};
        }
        for (CommandEntry& entry : entries) {
            std::string id = entry.id;
            if (const auto refused = m_withheld.find(id); refused != m_withheld.end()) {
                m_withheld.erase(refused);
            }
            m_entries.insert_or_assign(std::move(id), std::move(entry));
        }
        version = ++m_version;
    }
    notify(version);
    return {};
}

//=============================================================================================================

void CommandRegistry::set_admission(Admission admission)
{
    std::vector<CommandEntry> entries;
    {
        std::lock_guard lock(m_mutex);
        m_admission = admission;
        if (!admission) {
            return;
        }
        for (const auto& [id, entry] : m_entries) {
            entries.push_back(entry);
        }
    }
    // Decided outside the lock, as for add(): the admission may look at anything
    std::vector<std::pair<std::string, CommandError>> withheld;
    for (const CommandEntry& entry : entries) {
        if (std::optional<CommandError> refusal = admission(entry)) {
            withheld.emplace_back(entry.id, std::move(*refusal));
        }
    }
    if (withheld.empty()) {
        return;
    }
    std::uint64_t version = 0;
    {
        std::lock_guard lock(m_mutex);
        for (auto& [id, refusal] : withheld) {
            m_entries.erase(id);
            m_withheld.insert_or_assign(std::move(id), std::move(refusal));
        }
        version = ++m_version;
    }
    notify(version);
}

//=============================================================================================================

std::optional<CommandError> CommandRegistry::withheld(std::string_view id) const
{
    std::lock_guard lock(m_mutex);
    const auto it = m_withheld.find(id);
    return it == m_withheld.end() ? std::nullopt : std::optional<CommandError>(it->second);
}

//=============================================================================================================

bool CommandRegistry::remove(std::string_view id)
{
    std::uint64_t version = 0;
    {
        std::lock_guard lock(m_mutex);
        const auto it = m_entries.find(id);
        if (it == m_entries.end()) {
            return false;
        }
        m_entries.erase(it);
        version = ++m_version;
    }
    notify(version);
    return true;
}

//=============================================================================================================

std::size_t CommandRegistry::remove_prefix(std::string_view prefix)
{
    std::size_t removed = 0;
    std::uint64_t version = 0;
    {
        std::lock_guard lock(m_mutex);
        removed = std::erase_if(m_entries, [prefix](const auto& item) { return std::string_view(item.first).starts_with(prefix); });
        if (removed == 0) {
            return 0;
        }
        version = ++m_version;
    }
    notify(version);
    return removed;
}

//=============================================================================================================

std::optional<CommandEntry> CommandRegistry::find(std::string_view id) const
{
    std::lock_guard lock(m_mutex);
    const auto it = m_entries.find(id);
    return it == m_entries.end() ? std::nullopt : std::optional<CommandEntry>(it->second);
}

//=============================================================================================================

std::vector<CommandEntry> CommandRegistry::list(std::string_view prefix) const
{
    std::lock_guard lock(m_mutex);
    std::vector<CommandEntry> entries;
    for (auto it = m_entries.lower_bound(prefix); it != m_entries.end() && std::string_view(it->first).starts_with(prefix); ++it) {
        entries.push_back(it->second);
    }
    return entries;
}

//=============================================================================================================

std::vector<CommandEntry> CommandRegistry::list_group(std::string_view group) const
{
    std::lock_guard lock(m_mutex);
    std::vector<CommandEntry> entries;
    for (const auto& [id, entry] : m_entries) {
        if (entry.group == group) {
            entries.push_back(entry);
        }
    }
    return entries;
}

//=============================================================================================================

std::size_t CommandRegistry::size() const
{
    std::lock_guard lock(m_mutex);
    return m_entries.size();
}

//=============================================================================================================

CommandOutcome CommandRegistry::invoke(std::string_view id, const JSONObject& params) const
{
    CommandEntry::Handler handler;
    std::function<bool()> enabled;
    JSONObject schema;
    std::string when;
    {
        std::lock_guard lock(m_mutex);
        const auto it = m_entries.find(id);
        if (it == m_entries.end()) {
            if (const auto refused = m_withheld.find(id); refused != m_withheld.end()) {
                return std::unexpected(refused->second);
            }
            return std::unexpected(make_error("unknown_command", std::format("there is no command '{}'", id), "List the registry's commands."));
        }
        handler = it->second.handler;
        enabled = it->second.enabled;
        schema = it->second.params;
        when = it->second.when;
    }
    if (!handler) {
        return std::unexpected(make_error("not_invocable", std::format("'{}' only describes; it cannot be invoked", id), "Its description says what it describes; run the commands its group lists."));
    }
    if (enabled && !enabled()) {
        // What to do about it: the states it applies in, else where the description and the registry say it
        std::string hint = when.empty() ? std::string("It needs the application in another state first: its description says which, and 'enabled' in the registry "
                                                      "tells which commands apply now.")
                                        : std::format("It applies when the state is {}; the application's status tells the state now.", when);
        return std::unexpected(make_error("disabled", std::format("'{}' does not apply now", id), std::move(hint)));
    }
    const std::vector<std::string> problems = check_json_schema(params, schema);
    if (!problems.empty()) {
        std::string message = std::format("the parameters of '{}' do not match its schema", id);
        for (const std::string& problem : problems) {
            message += "; " + problem;
        }
        std::string hint = json_schema_hint(params, schema);
        return std::unexpected(make_error("invalid_params", std::move(message), hint.empty() ? std::string("Read the entry's 'params' schema.") : std::move(hint)));
    }
    return handler(apply_schema_defaults(params, schema));
}

//=============================================================================================================

std::uint64_t CommandRegistry::version() const
{
    std::lock_guard lock(m_mutex);
    return m_version;
}

//=============================================================================================================

std::uint64_t CommandRegistry::subscribe(Listener listener)
{
    std::lock_guard lock(m_mutex);
    const std::uint64_t handle = m_nextListener++;
    m_listeners.emplace(handle, std::move(listener));
    return handle;
}

//=============================================================================================================

void CommandRegistry::unsubscribe(std::uint64_t handle)
{
    std::lock_guard lock(m_mutex);
    m_listeners.erase(handle);
}

//=============================================================================================================

void CommandRegistry::notify(std::uint64_t version)
{
    std::vector<Listener> listeners;
    {
        std::lock_guard lock(m_mutex);
        listeners.reserve(m_listeners.size());
        for (const auto& [handle, listener] : m_listeners) {
            listeners.push_back(listener);
        }
    }
    for (const Listener& listener : listeners) {
        listener(version);
    }
}

//=============================================================================================================

JSONObject CommandRegistry::to_json() const
{
    // Serialised outside the lock: an enabled predicate may use the registry
    std::vector<CommandEntry> entries;
    std::uint64_t version = 0;
    {
        std::lock_guard lock(m_mutex);
        version = m_version;
        entries.reserve(m_entries.size());
        for (const auto& [id, entry] : m_entries) {
            entries.push_back(entry);
        }
    }
    JSONArray commands;
    commands.reserve(entries.size());
    for (const CommandEntry& entry : entries) {
        commands.append(entry.to_json());
    }
    return JSONObject{{"schema", "mne-cpp.command-registry/1"}, {"version", static_cast<std::int64_t>(version)}, {"commands", commands}};
}
