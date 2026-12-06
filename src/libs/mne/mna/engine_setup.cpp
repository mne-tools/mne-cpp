//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     engine_setup.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    EngineSetup, SetupSource, SetupOutput and SetupExecution definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "engine_setup.h"

#include "detail/struct_codec.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

/** @return @p value as an unsigned integer, or @p fallback if it is no whole number of at least 0. */
std::uint64_t unsigned_of(const JSONValue& value, std::uint64_t fallback)
{
    const std::int64_t number = value.to_integer(-1);
    return number < 0 ? fallback : static_cast<std::uint64_t>(number);
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS SetupSource
//=============================================================================================================

JSONObject SetupSource::to_json() const
{
    JSONObject json;
    json.insert("id", id);
    json.insert("type", type);
    json.insert("attributes", attributes);
    json.insert("reference", reference);
    if (!clock_domain.empty()) {
        JSONObject clock;
        clock.insert("domain", clock_domain);
        clock.insert("ticks_per_second", static_cast<std::int64_t>(ticks_per_second));
        clock.insert("ticks_per_sample", static_cast<std::int64_t>(ticks_per_sample));
        clock.insert("origin_tick", origin_tick);
        json.insert("clock", clock);
    }
    return json;
}

//=============================================================================================================

SetupSource SetupSource::from_json(const JSONObject& json)
{
    SetupSource source;
    source.id = json["id"].to_std_string();
    source.type = std::string(json["type"].to_string(source.type));
    source.attributes = json["attributes"].to_object();
    source.reference = json["reference"].to_bool(false);
    const JSONObject& clock = json["clock"].to_object();
    source.clock_domain = clock["domain"].to_std_string();
    source.ticks_per_second = unsigned_of(clock["ticks_per_second"], 0);
    source.ticks_per_sample = unsigned_of(clock["ticks_per_sample"], 1);
    source.origin_tick = clock["origin_tick"].to_integer(0);
    return source;
}

//=============================================================================================================
// DEFINE MEMBER METHODS SetupOutput
//=============================================================================================================

JSONObject SetupOutput::to_json() const
{
    JSONObject json;
    json.insert("name", name);
    json.insert("node", node);
    json.insert("port", port);
    return json;
}

//=============================================================================================================

SetupOutput SetupOutput::from_json(const JSONObject& json)
{
    SetupOutput output;
    output.name = json["name"].to_std_string();
    output.node = json["node"].to_std_string();
    output.port = json["port"].to_std_string();
    return output;
}

//=============================================================================================================
// DEFINE MEMBER METHODS SetupExecution
//=============================================================================================================

JSONObject SetupExecution::to_json() const
{
    JSONObject json;
    json.insert("block_size", block_size);
    json.insert("parallel", parallel);
    json.insert("threads", threads);
    json.insert("lanes", lanes);
    json.insert("team_size", team_size);
    json.insert("block_budget_us", block_budget_us);
    json.insert("overload_blocks", overload_blocks);
    json.insert("recovery_blocks", recovery_blocks);
    json.insert("timeout_ms", timeout_ms);
    json.insert("max_blocks", max_blocks);
    if (timing) {
        json.insert("timing", timing);
    }
    return json;
}

//=============================================================================================================

SetupExecution SetupExecution::from_json(const JSONObject& json)
{
    SetupExecution execution;
    execution.block_size = json["block_size"].to_integer(execution.block_size);
    execution.parallel = json["parallel"].to_bool(execution.parallel);
    execution.threads = json["threads"].to_int(execution.threads);
    execution.lanes = json["lanes"].to_int(execution.lanes);
    execution.team_size = json["team_size"].to_int(execution.team_size);
    execution.block_budget_us = json["block_budget_us"].to_double(execution.block_budget_us);
    execution.overload_blocks = json["overload_blocks"].to_int(execution.overload_blocks);
    execution.recovery_blocks = json["recovery_blocks"].to_int(execution.recovery_blocks);
    execution.timeout_ms = json["timeout_ms"].to_double(execution.timeout_ms);
    execution.max_blocks = json["max_blocks"].to_integer(execution.max_blocks);
    execution.timing = json["timing"].to_bool(execution.timing);
    return execution;
}

//=============================================================================================================
// DEFINE MEMBER METHODS EngineSetup
//=============================================================================================================

JSONObject EngineSetup::to_json() const
{
    JSONObject json = extras;
    json["name"] = name;
    json["description"] = description;
    json["sources"] = detail::to_json_array(sources);
    json["graph"] = graph.to_json();
    json["policies"] = policies;
    json["outputs"] = detail::to_json_array(outputs);
    json["execution"] = execution.to_json();
    if (!safety.empty()) {
        json["safety"] = safety;
    }
    return json;
}

//=============================================================================================================

EngineSetup EngineSetup::from_json(const JSONObject& json)
{
    EngineSetup setup;
    setup.name = json["name"].to_std_string();
    setup.description = json["description"].to_std_string();
    setup.sources = detail::from_json_array<SetupSource>(json["sources"]);
    setup.graph = PipelineGraph::from_json(json["graph"].to_object());
    setup.policies = json["policies"].to_object();
    setup.outputs = detail::from_json_array<SetupOutput>(json["outputs"]);
    setup.execution = SetupExecution::from_json(json["execution"].to_object());
    setup.safety = json["safety"].to_object();
    setup.extras = json.without({"name", "description", "sources", "graph", "policies", "outputs", "execution", "safety"});
    return setup;
}

//=============================================================================================================

CBORMap EngineSetup::to_cbor() const
{
    JSONObject json = to_json();
    json.remove("graph");
    CBORMap cbor = CBORMap::from_json_object(json);
    cbor.insert("graph", graph.to_cbor());
    return cbor;
}

//=============================================================================================================

EngineSetup EngineSetup::from_cbor(const CBORMap& cbor)
{
    EngineSetup setup = from_json(cbor.to_json_object({"graph"}));
    setup.graph = PipelineGraph::from_cbor(cbor["graph"].to_map());
    return setup;
}
