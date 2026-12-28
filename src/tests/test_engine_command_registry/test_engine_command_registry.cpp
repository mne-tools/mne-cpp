//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_engine_command_registry.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests of the CommandRegistry (T15.1, D40): entries, JSON Schema generation and validation, invocation with
 *           structured errors, notifications, the adapters for operations, device controls and node parameters, and
 *           the JSON export.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/acq/acquisition_device.h>
#include <mne/core/constants.h>
#include <mne/core/info.h>
#include <mne/dsp/filter/iir_filter.h>
#include <mne/engine/block_executor.h>
#include <mne/engine/command_registry.h>
#include <mne/engine/command_schema.h>
#include <mne/engine/compiled_graph.h>
#include <mne/engine/engine_api.h>
#include <mne/engine/node.h>
#include <mne/engine/node_parameter.h>
#include <mne/engine/nodes/evoked_stream.h>
#include <mne/engine/nodes/filter_stream.h>
#include <mne/engine/operation_registry.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// HELPERS
//=============================================================================================================

namespace
{

/** A source of a stimulus channel with an onset every 50 samples and a constant channel, at 1 kHz. */
class PulseSource : public SourceNode
{
public:
    NodeSpec spec() const override
    {
        return {.type = "test_pulses", .inputs = {}, .outputs = {"out"}};
    }
    EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> /*inputs*/, Eigen::Index max_samples) override
    {
        m_max = max_samples;
        auto info = std::make_shared<Info>();
        info->sfreq = 1000.0f;
        for (const bool stim : {false, true}) {
            ChannelInfo ch;
            ch.ch_name = stim ? "STI 014" : "MEG 0001";
            ch.kind = stim ? FIFFV_STIM_CH : FIFFV_MEG_CH;
            ch.unit = stim ? FIFF_UNIT_NONE : FIFF_UNIT_T;
            info->chs.push_back(ch);
            info->ch_names.push_back(ch.ch_name);
        }
        info->nchan = 2;
        return std::vector<SignalInfo>{{.channels = 2, .sfreq = 1000.0, .info = info, .geometry = {}}};
    }
    BlockResult acquire(std::chrono::nanoseconds /*timeout*/) noexcept override
    {
        m_first = m_next;
        m_next += static_cast<std::uint64_t>(m_max);
        return {};
    }
    BlockResult process(std::span<const BlockView> /*inputs*/, std::span<const BlockWriteView> outputs) noexcept override
    {
        auto out = outputs.front().data();
        for (Eigen::Index s = 0; s < out.cols(); ++s) {
            out(0, s) = 1e-12;
            out(1, s) = (m_first + static_cast<std::uint64_t>(s)) % 50U == 10U ? 1.0 : 0.0;
        }
        return {};
    }
    void reset() noexcept override
    {
    }
    Eigen::Index acquired_samples() const noexcept override
    {
        return m_max;
    }
    std::uint64_t acquired_first_sample() const noexcept override
    {
        return m_first;
    }

private:
    Eigen::Index m_max = 0;
    std::uint64_t m_first = 0;
    std::uint64_t m_next = 0;
};

/** An application command with an integer and a choice parameter and an echo handler. */
CommandEntry echo_entry(const std::string& id)
{
    CommandEntry entry;
    entry.id = id;
    entry.label = "Echo";
    entry.group = "Test";
    entry.menu_path = "Tools/Echo";
    entry.default_shortcut = "Ctrl+E";
    entry.kind = CommandKind::Instant;
    entry.params = JSONObject{{"type", "object"},
                              {"properties", JSONObject{{"count", JSONObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 10}, {"default", 2}}}, {"mode", JSONObject{{"type", "string"}, {"enum", JSONArray{"a", "b"}}}}}},
                              {"required", JSONArray{"mode"}},
                              {"additionalProperties", false}};
    entry.result = JSONObject{{"type", "object"}};
    entry.examples.push_back(JSONObject{{"mode", "a"}});
    entry.examples.push_back(JSONObject{{"mode", "b"}, {"count", 3}});
    entry.source = "application";
    entry.handler = [](const JSONObject& params) -> CommandOutcome {
        if (params["mode"].to_string() == "b" && params["count"].to_int() == 9) {
            return std::unexpected(CommandError{.code = "failed", .message = "nine b", .hint = "fewer"});
        }
        return JSONValue(params);
    };
    return entry;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestEngineCommandRegistry
 */
class TestEngineCommandRegistry
{
public:
    void schemaValidation();
    void entriesAndNotifications();
    void invocation();
    void admission();
    void operationsAdapter();
    void deviceControlsAdapter();
    void nodeParametersAdapter();
    void jsonExport();
};

//=============================================================================================================

void TestEngineCommandRegistry::schemaValidation()
{
    const JSONObject schema{{"type", "object"},
                            {"properties",
                             JSONObject{{"n", JSONObject{{"type", "integer"}, {"minimum", 0}, {"maximum", 5}}},
                                        {"x", JSONObject{{"type", JSONArray{"string", "number"}}}},
                                        {"pair", JSONObject{{"type", "array"}, {"prefixItems", JSONArray{JSONObject{{"type", "boolean"}}, JSONObject{{"type", "string"}}}}, {"minItems", 2}, {"maxItems", 2}}},
                                        {"list", JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "number"}, {"maximum", 1}}}}}}},
                            {"required", JSONArray{"n"}},
                            {"additionalProperties", false}};
    MNE_VERIFY(check_json_schema(JSONObject{{"n", 3}, {"x", "s"}, {"pair", JSONArray{true, "a"}}, {"list", JSONArray{0.5, 1}}}, schema).empty());
    MNE_VERIFY(check_json_schema(JSONObject{{"n", 3}, {"x", 2.5}}, schema).empty());
    MNE_COMPARE(check_json_schema(JSONObject{}, schema).size(), std::size_t{1});                   // required
    MNE_COMPARE(check_json_schema(JSONObject{{"n", 2.5}}, schema).size(), std::size_t{1});         // not an integer
    MNE_COMPARE(check_json_schema(JSONObject{{"n", 6}}, schema).size(), std::size_t{1});           // maximum
    MNE_COMPARE(check_json_schema(JSONObject{{"n", -1}}, schema).size(), std::size_t{1});          // minimum
    MNE_COMPARE(check_json_schema(JSONObject{{"n", 1}, {"y", 1}}, schema).size(), std::size_t{1}); // additional
    MNE_COMPARE(check_json_schema(JSONObject{{"n", 1}, {"x", true}}, schema).size(), std::size_t{1});
    MNE_COMPARE(check_json_schema(JSONObject{{"n", 1}, {"pair", JSONArray{"a", "b"}}}, schema).size(), std::size_t{1});
    MNE_COMPARE(check_json_schema(JSONObject{{"n", 1}, {"pair", JSONArray{true}}}, schema).size(), std::size_t{1});
    MNE_COMPARE(check_json_schema(JSONObject{{"n", 1}, {"list", JSONArray{2}}}, schema).front(), std::string("/list/0: 2 is above the maximum 1"));
    MNE_COMPARE(check_json_schema(JSONValue(3), schema).size(), std::size_t{1});
    const JSONObject alternatives{{"type", "object"}, {"oneOf", JSONArray{JSONObject{{"required", JSONArray{"windows"}}}, JSONObject{{"required", JSONArray{"query", "matches"}}}}}};
    MNE_VERIFY(check_json_schema(JSONObject{{"windows", JSONArray{}}}, alternatives).empty());
    MNE_VERIFY(check_json_schema(JSONObject{{"query", JSONObject{}}, {"matches", JSONArray{}}}, alternatives).empty());
    MNE_VERIFY(!check_json_schema(JSONObject{{"query", JSONObject{}}}, alternatives).empty());
    MNE_VERIFY(!check_json_schema(JSONObject{{"query", JSONObject{}}, {"matches", JSONArray{}}, {"windows", JSONArray{}}}, alternatives).empty());
    MNE_VERIFY(!check_json_schema(1, JSONObject{{"oneOf", JSONArray{JSONObject{{"type", "integer"}}, JSONObject{{"type", "number"}}}}}).empty());
    MNE_VERIFY(!check_json_schema(1, JSONObject{{"oneOf", JSONArray{}}}).empty());
    // Exclusive bounds: a rejection threshold must be above 0, a fraction below 1
    const JSONObject positive{{"type", "number"}, {"exclusiveMinimum", 0.0}, {"exclusiveMaximum", 1.0}};
    MNE_VERIFY(check_json_schema(JSONValue(0.5), positive).empty());
    MNE_COMPARE(check_json_schema(JSONValue(0.0), positive).front(), std::string("/: 0 is not above 0"));
    MNE_COMPARE(check_json_schema(JSONValue(1.0), positive).front(), std::string("/: 1 is not below 1"));
    MNE_COMPARE(apply_schema_defaults(JSONObject{}, JSONObject{{"properties", JSONObject{{"k", JSONObject{{"default", 7}}}}}})["k"].to_int(), 7);

    // The hint says what is allowed where a value does not match
    MNE_COMPARE(json_schema_hint(JSONObject{{"n", 3}}, schema), std::string());
    MNE_COMPARE(json_schema_hint(JSONObject{}, schema), std::string("n: give it, an integer from 0 to 5"));
    MNE_COMPARE(json_schema_hint(JSONObject{{"n", 1}, {"y", 1}}, schema), std::string("the properties are 'list', 'n', 'pair', 'x'"));
    MNE_COMPARE(json_schema_hint(JSONObject{{"n", 1}, {"x", true}}, schema), std::string("x: of the types string, number"));
    MNE_COMPARE(json_schema_hint(JSONObject{{"n", 1}, {"pair", JSONArray{true}}}, schema), std::string("pair: an array of 2 to 2 items"));
    MNE_COMPARE(json_schema_hint(JSONObject{{"n", 1}, {"list", JSONArray{0.5, 2}}}, schema), std::string("list/1: a number of at most 1"));
    MNE_COMPARE(json_schema_hint(JSONValue(3), schema), std::string("/: an object"));
    MNE_COMPARE(json_schema_hint(JSONValue(2.0), positive), std::string("/: a number above 0 and below 1"));
    const JSONObject nested{{"type", "object"},
                            {"properties",
                             JSONObject{{"inner", JSONObject{{"type", "object"}, {"properties", JSONObject{{"on", JSONObject{{"type", "boolean"}}}}}, {"required", JSONArray{"on"}}, {"additionalProperties", false}}},
                                        {"ids", JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "string"}}}, {"maxItems", 1}}},
                                        {"unit", JSONObject{{"type", "number"}, {"minimum", 0}, {"x-unit", "mm"}}},
                                        {"top", JSONObject{{"type", "number"}, {"maximum", 1}, {"exclusiveMaximum", 2}}},
                                        {"name", JSONObject{{"type", "string"}}},
                                        {"any", JSONObject{}}}},
                            {"additionalProperties", false}};
    MNE_COMPARE(json_schema_hint(JSONObject{{"inner", JSONObject{{"off", 1}}}}, nested), std::string("inner/on: give it, true or false; inner: the properties are 'on'"));
    MNE_COMPARE(json_schema_hint(JSONObject{{"ids", JSONArray{"a", "b"}}}, nested), std::string("ids: an array of at most 1 items, each a string"));
    MNE_COMPARE(json_schema_hint(JSONObject{{"unit", -1}, {"top", 3}, {"name", 1}}, nested),
                std::string("name: a string; top: a number of at most 1 and below 2; unit: a number of at least 0 (mm)"));
    MNE_COMPARE(json_schema_hint(JSONObject{{"inner", 1}}, nested), std::string("inner: an object"));
    MNE_COMPARE(json_schema_hint(JSONObject{{"inner", JSONObject{{"on", true}}}, {"any", 1}}, nested), std::string());
    MNE_COMPARE(json_schema_hint(JSONValue(1), JSONObject{{"type", "string"}, {"enum", JSONArray{"a", 2}}}), std::string("/: one of 'a', 2"));
    MNE_COMPARE(json_schema_hint(JSONArray{}, JSONObject{{"type", "array"}, {"minItems", 1}}), std::string("/: an array of at least 1 items"));
    MNE_COMPARE(json_schema_hint(JSONValue(-1), JSONObject{{"minimum", 0}}), std::string("/: any value"));

    // Generated from a parameter description: type, range, options, unit, default
    for (const NodeParameterInfo& info : EvokedStream::parameter_infos()) {
        const JSONObject generated = node_parameter_schema(info);
        MNE_VERIFY(generated.contains("type"));
        MNE_VERIFY2(check_json_schema(parameter_to_json(info.default_value), generated).empty(), info.id.c_str());
    }
    const std::vector<NodeParameterInfo> filter = FilterStream::parameter_infos();
    const JSONObject order = node_parameter_schema(filter[1]);
    MNE_COMPARE(order["type"].to_string(), std::string_view("integer"));
    MNE_COMPARE(order["maximum"].to_int(), 16);
    MNE_COMPARE(node_parameter_schema(filter[0])["enum"].to_array().size(), std::size_t{4});
    MNE_COMPARE(node_parameter_schema(filter[3])["x-unit"].to_string(), std::string_view("Hz"));
}

//=============================================================================================================

void TestEngineCommandRegistry::entriesAndNotifications()
{
    CommandRegistry registry;
    std::vector<std::uint64_t> seen;
    const std::uint64_t handle = registry.subscribe([&seen](std::uint64_t version) { seen.push_back(version); });
    MNE_VERIFY(registry.add(echo_entry("app.echo")));
    MNE_COMPARE(registry.add(echo_entry("app.echo")).error().code, EngineErrorCode::InvalidParameter); // taken
    MNE_VERIFY(registry.add(echo_entry("app.echo"), true));                                            // replaced
    CommandEntry broken = echo_entry("app.broken");
    broken.examples.push_back(JSONObject{{"mode", "c"}});
    MNE_COMPARE(registry.add(broken).error().code, EngineErrorCode::InvalidParameter); // an example off its schema
    MNE_COMPARE(registry.add(CommandEntry{}).error().code, EngineErrorCode::InvalidParameter);
    std::vector<CommandEntry> batch;
    batch.push_back(echo_entry("devices/a/x"));
    batch.push_back(echo_entry("devices/a/y"));
    batch.push_back(echo_entry("devices/b/x"));
    MNE_VERIFY(registry.add_all(std::move(batch)));
    MNE_COMPARE(seen, (std::vector<std::uint64_t>{1, 2, 3}));
    MNE_COMPARE(registry.version(), std::uint64_t{3});
    MNE_COMPARE(registry.size(), std::size_t{4});

    MNE_COMPARE(registry.list("devices/a/").size(), std::size_t{2});
    MNE_COMPARE(registry.list().size(), std::size_t{4});
    MNE_COMPARE(registry.list_group("Test").size(), std::size_t{4});
    MNE_COMPARE(registry.find("app.echo")->menu_path, std::string("Tools/Echo"));
    MNE_VERIFY(!registry.find("nope"));
    MNE_COMPARE(registry.remove_prefix("devices/a/"), std::size_t{2});
    MNE_COMPARE(registry.remove_prefix("devices/a/"), std::size_t{0});
    MNE_VERIFY(registry.remove("devices/b/x"));
    MNE_VERIFY(!registry.remove("devices/b/x"));
    MNE_COMPARE(seen.back(), std::uint64_t{5});
    registry.unsubscribe(handle);
    MNE_VERIFY(registry.add(echo_entry("app.other")));
    MNE_COMPARE(seen.size(), std::size_t{5});
    MNE_COMPARE(registry.version(), std::uint64_t{6});
}

//=============================================================================================================

void TestEngineCommandRegistry::invocation()
{
    CommandRegistry registry;
    bool on = true;
    CommandEntry entry = echo_entry("app.echo");
    entry.enabled = [&on]() {
        return on;
    };
    MNE_VERIFY(registry.add(std::move(entry)));
    CommandEntry described = echo_entry("app.describe");
    described.handler = nullptr;
    MNE_VERIFY(registry.add(std::move(described)));

    // Defaults are filled in
    const CommandOutcome echoed = registry.invoke("app.echo", JSONObject{{"mode", "a"}});
    MNE_VERIFY(echoed);
    MNE_COMPARE(echoed->to_object()["count"].to_int(), 2);
    MNE_COMPARE(registry.invoke("nope").error().code, std::string("unknown_command"));
    MNE_COMPARE(registry.invoke("app.describe", JSONObject{{"mode", "a"}}).error().code, std::string("not_invocable"));
    const CommandOutcome invalid = registry.invoke("app.echo", JSONObject{{"count", 99}});
    MNE_COMPARE(invalid.error().code, std::string("invalid_params"));
    MNE_VERIFY(invalid.error().message.find("required") != std::string::npos);
    MNE_VERIFY(invalid.error().message.find("maximum") != std::string::npos);
    MNE_COMPARE(invalid.error().hint, std::string("mode: give it, one of 'a', 'b'; count: an integer from 1 to 10"));
    MNE_COMPARE(registry.invoke("app.echo", JSONObject{{"mode", "c"}}).error().hint, std::string("mode: one of 'a', 'b'"));
    const CommandOutcome failed = registry.invoke("app.echo", JSONObject{{"mode", "b"}, {"count", 9}});
    MNE_COMPARE(failed.error().code, std::string("failed"));
    MNE_COMPARE(failed.error().to_json()["hint"].to_string(), std::string_view("fewer"));
    on = false;
    const CommandOutcome disabled = registry.invoke("app.echo", JSONObject{{"mode", "a"}});
    MNE_COMPARE(disabled.error().code, std::string("disabled"));
    // The hint says what to do: the states it applies in, else where to look
    MNE_VERIFY(disabled.error().hint.find(registry.find("app.echo")->when.empty() ? "enabled" : "state is") != std::string::npos);
    MNE_COMPARE(registry.find("app.echo")->to_json()["enabled"].to_bool(), false);

    // Engine errors become codes in snake case with a hint
    const CommandError busy = command_error(EngineError{.code = EngineErrorCode::Busy, .message = "full"});
    MNE_COMPARE(busy.code, std::string("busy"));
    MNE_VERIFY(!busy.hint.empty());
    MNE_COMPARE(command_error(EngineError{.code = EngineErrorCode::InvalidParameter, .message = ""}).code, std::string("invalid_parameter"));
    // Every kind of engine error tells a client what to do
    for (const EngineErrorCode code : {EngineErrorCode::InvalidGraph, EngineErrorCode::InvalidParameter, EngineErrorCode::ShapeMismatch, EngineErrorCode::UnknownType,
                                       EngineErrorCode::UnknownData, EngineErrorCode::NotPrepared, EngineErrorCode::NotReady, EngineErrorCode::Source, EngineErrorCode::Timeout,
                                       EngineErrorCode::EndOfStream, EngineErrorCode::SamplesLost, EngineErrorCode::Failed, EngineErrorCode::Busy}) {
        MNE_VERIFY(!command_error(EngineError{.code = code, .message = "x"}).hint.empty());
    }
    MNE_COMPARE(effect_names(EffectObserve | EffectWriteFile), (std::vector<std::string>{"observe", "write_file"}));
    MNE_COMPARE(to_string(CommandKind::Job), std::string_view("job"));
}

//=============================================================================================================

void TestEngineCommandRegistry::admission()
{
    // A read-only profile: entries that write files are withheld, those there and those added later
    CommandRegistry registry;
    CommandEntry writes = echo_entry("app.write");
    writes.effects = EffectWriteFile;
    MNE_VERIFY(registry.add(echo_entry("app.echo")));
    MNE_VERIFY(registry.add(writes));
    std::uint64_t notified = 0;
    registry.subscribe([&notified](std::uint64_t version) { notified = version; });
    registry.set_admission([](const CommandEntry& entry) -> std::optional<CommandError> {
        if ((entry.effects & ~static_cast<std::uint32_t>(EffectObserve)) != 0U) {
            return CommandError{"read_only", std::format("'{}' writes", entry.id), "Open the file in the full application."};
        }
        return std::nullopt;
    });
    MNE_VERIFY(!registry.find("app.write"));
    MNE_VERIFY(registry.find("app.echo"));
    MNE_COMPARE(notified, registry.version());
    // add_all() takes the others and succeeds; nothing withheld is listed or exported
    CommandEntry later = echo_entry("app.save");
    later.effects = EffectObserve | EffectWriteFile;
    std::vector<CommandEntry> entries;
    entries.push_back(later);
    entries.push_back(echo_entry("app.look"));
    MNE_VERIFY(registry.add_all(std::move(entries)));
    MNE_COMPARE(registry.size(), std::size_t(2));
    MNE_COMPARE(registry.list("app.").size(), std::size_t(2));
    const std::string json = JSONDocument(registry.to_json()).to_json();
    MNE_VERIFY(json.find("app.save") == std::string::npos && json.find("app.write") == std::string::npos);
    // Invoking a withheld entry answers with the admission's error, an entry never added with unknown_command
    const CommandOutcome refused = registry.invoke("app.save", JSONObject{{"mode", "a"}});
    MNE_COMPARE(refused.error().code, std::string("read_only"));
    MNE_COMPARE(refused.error().hint, std::string("Open the file in the full application."));
    MNE_COMPARE(registry.withheld("app.write")->message, std::string("'app.write' writes"));
    MNE_VERIFY(!registry.withheld("app.echo"));
    MNE_COMPARE(registry.invoke("app.nothing").error().code, std::string("unknown_command"));
    // Without an admission every entry is taken again; one added again is no longer withheld
    registry.set_admission({});
    MNE_VERIFY(registry.add(writes));
    MNE_VERIFY(registry.find("app.write"));
    MNE_VERIFY(!registry.withheld("app.write"));
    MNE_VERIFY(registry.invoke("app.write", JSONObject{{"mode", "a"}}));
}

//=============================================================================================================

void TestEngineCommandRegistry::operationsAdapter()
{
    CommandRegistry registry;
    Engine engine;
    const auto added = add_operations(registry, OperationRegistry::instance(), engine);
    MNE_VERIFY(added);
    MNE_COMPARE(*added, OperationRegistry::instance().registered_ops().size());
    MNE_VERIFY(*added > 0);
    const std::optional<CommandEntry> load = registry.find("operations/load_fiff_raw");
    MNE_VERIFY(load);
    MNE_COMPARE(load->source, std::string("operation"));
    MNE_COMPARE(load->group, std::string("io"));
    MNE_VERIFY(load->params["properties"]["attributes"]["properties"].to_object().contains("raw_path"));
    // A required attribute missing, then a file that does not exist: structured errors
    MNE_COMPARE(registry.invoke("operations/load_fiff_raw").error().code, std::string("invalid_params"));
    const CommandOutcome missing = registry.invoke("operations/load_fiff_raw", JSONObject{{"attributes", JSONObject{{"raw_path", "/nonexistent/raw.fif"}}}});
    MNE_VERIFY(!missing);
    MNE_VERIFY(!missing.error().message.empty());
    const CommandOutcome noInput = registry.invoke("operations/filter_bandpass", JSONObject{{"inputs", JSONObject{{"raw_data", "nothing"}}}});
    MNE_VERIFY(noInput.error().code == "unknown_data" || noInput.error().code == "unknown_type"); // no such handle, or no implementation linked
}

//=============================================================================================================

void TestEngineCommandRegistry::deviceControlsAdapter()
{
    auto opened = AcquisitionDevice::open("synthetic://?eeg=2&meg=0&stim=off&realtime=false&duration=1&alpha=0");
    MNE_VERIFY(opened);
    auto device = std::make_shared<AcquisitionDevice>(std::move(*opened));
    CommandRegistry registry;
    const auto added = add_device_controls(registry, "amp", device);
    MNE_VERIFY(added);
    MNE_COMPARE(*added, device->controls().size());
    const std::optional<CommandEntry> gain = registry.find("devices/amp/gain");
    MNE_VERIFY(gain);
    MNE_COMPARE(gain->kind, CommandKind::Parameter);
    MNE_COMPARE(gain->params["properties"]["value"]["maximum"].to_double(), 1000.0);
    MNE_COMPARE(gain->effects, std::uint32_t{EffectConfigure});
    MNE_COMPARE(registry.find("devices/amp/samples")->kind, CommandKind::Status);
    const std::optional<CommandEntry> inject = registry.find("devices/amp/inject_event");
    MNE_COMPARE(inject->kind, CommandKind::Command);
    MNE_COMPARE(inject->when, std::string("running"));
    MNE_COMPARE(inject->params["properties"]["arguments"]["prefixItems"].to_array().size(), std::size_t{1});

    // Written and read back through the device's control path; a value out of range never reaches it
    const CommandOutcome written = registry.invoke("devices/amp/gain", JSONObject{{"value", 2.5}});
    MNE_VERIFY2(written, written ? "" : written.error().message.c_str());
    MNE_COMPARE(written->to_object()["value"].to_double(), 2.5);
    MNE_COMPARE(registry.invoke("devices/amp/gain")->to_object()["value"].to_double(), 2.5);
    MNE_COMPARE(registry.invoke("devices/amp/gain", JSONObject{{"value", 5000.0}}).error().code, std::string("invalid_params"));
    MNE_VERIFY(registry.invoke("devices/amp/samples"));
    MNE_COMPARE(registry.invoke("devices/amp/inject_event", JSONObject{{"arguments", JSONArray{1, 2}}}).error().code, std::string("invalid_params"));
    // Invoked while the device is not running: the device refuses, the registry reports it
    MNE_COMPARE(registry.invoke("devices/amp/inject_event", JSONObject{{"arguments", JSONArray{7}}}).error().code, std::string("device_error"));

    // Gone with the device
    device.reset();
    MNE_COMPARE(registry.invoke("devices/amp/gain").error().code, std::string("gone"));
    MNE_COMPARE(registry.remove_prefix("devices/amp/"), *added);
    MNE_COMPARE(add_device_controls(registry, "x", nullptr).error().code, EngineErrorCode::InvalidParameter);
}

//=============================================================================================================

void TestEngineCommandRegistry::nodeParametersAdapter()
{
    EvokedStream::Settings settings;
    settings.pre_stim = 5;
    settings.post_stim = 20;
    settings.trigger_channel = 1;
    settings.averages = 2;
    settings.event_codes = {1};
    NodeGraph graph;
    graph.add("source", std::make_shared<PulseSource>())
        .add("filter", std::make_shared<FilterStream>(FilterStream::Settings{.type = IIRFilter::LowPass, .order = 2, .l_freq = 1.0, .h_freq = 100.0, .picks = {}}))
        .add("average", std::make_shared<EvokedStream>(settings));
    graph.connect("source", "filter").connect("filter", "average");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 10});
    MNE_VERIFY(compiled);
    auto executor = std::make_shared<BlockExecutor>(*compiled);
    CommandRegistry registry;
    const auto added = add_node_parameters(registry, executor);
    MNE_VERIFY(added);
    MNE_COMPARE(registry.list("pipeline/filter/").size(), FilterStream::parameter_infos().size());
    MNE_COMPARE(registry.list("pipeline/average/").size(), EvokedStream::parameter_infos().size() + 1);
    const std::optional<CommandEntry> hfreq = registry.find("pipeline/filter/h_freq");
    MNE_VERIFY(hfreq);
    MNE_COMPARE(hfreq->apply, ParameterApply::BlockBoundary);
    MNE_VERIFY(hfreq->params["properties"].to_object().contains("at"));
    MNE_COMPARE(hfreq->ui_hints["widget"].to_string(), std::string_view("slider"));
    MNE_COMPARE(registry.find("pipeline/average/post_stim")->apply, ParameterApply::Restart);

    // A change through the registry goes through the mailbox and is committed at the sample asked for
    const CommandOutcome set = registry.invoke("pipeline/filter/h_freq", JSONObject{{"value", 30}, {"at", 25}});
    MNE_VERIFY2(set, set ? "" : set.error().message.c_str());
    MNE_COMPARE(set->to_object()["value"].to_double(), 30.0);
    MNE_COMPARE(set->to_object()["apply"].to_string(), std::string_view("block_boundary"));
    MNE_VERIFY(executor->run({.max_blocks = 10}));
    const std::vector<ParameterCommit> commits = executor->retire_parameters();
    MNE_COMPARE(commits.size(), std::size_t{1});
    MNE_COMPARE(commits.front().sample, std::uint64_t{30});
    MNE_COMPARE(registry.invoke("pipeline/filter/h_freq")->to_object()["value"].to_double(), 30.0);
    MNE_COMPARE(registry.invoke("pipeline/filter/h_freq", JSONObject{{"value", 900.0}}).error().code, std::string("invalid_parameter"));
    MNE_COMPARE(registry.invoke("pipeline/filter/h_freq", JSONObject{{"value", 20.0}, {"at", "later"}}).error().code, std::string("invalid_params"));
    MNE_COMPARE(registry.invoke("pipeline/filter/type", JSONObject{{"value", "comb"}}).error().code, std::string("invalid_params"));

    // A restart parameter through the registry: a rebuilt graph, swapped in when the executor runs next
    MNE_VERIFY(registry.invoke("pipeline/average/post_stim", JSONObject{{"value", 30}}));
    MNE_VERIFY(executor->run({.max_blocks = 10}));
    MNE_COMPARE(executor->stats().swaps, std::uint64_t{1});
    MNE_COMPARE(registry.invoke("pipeline/average/post_stim")->to_object()["value"].to_int(), 30);

    // The published result as a status entry
    MNE_VERIFY(executor->run({.max_blocks = 10}));
    const CommandOutcome result = registry.invoke("pipeline/average/results/evoked");
    MNE_VERIFY2(result, result ? "" : result.error().message.c_str());
    MNE_COMPARE(result->to_object()["kind"].to_string(), std::string_view("evoked"));
    MNE_VERIFY(result->to_object()["version"].to_int() > 0);
    MNE_VERIFY(check_json_schema(*result, registry.find("pipeline/average/results/evoked")->result).empty());

    executor.reset();
    MNE_COMPARE(registry.invoke("pipeline/filter/h_freq").error().code, std::string("gone"));
    MNE_COMPARE(registry.invoke("pipeline/average/results/evoked").error().code, std::string("gone"));
    MNE_COMPARE(add_node_parameters(registry, nullptr).error().code, EngineErrorCode::InvalidGraph);
}

//=============================================================================================================

void TestEngineCommandRegistry::jsonExport()
{
    CommandRegistry registry;
    Engine engine;
    MNE_VERIFY(registry.add(echo_entry("app.echo")));
    MNE_VERIFY(add_operations(registry, OperationRegistry::instance(), engine));
    const JSONObject exported = registry.to_json();
    MNE_COMPARE(exported["schema"].to_string(), std::string_view("mne-cpp.command-registry/1"));
    const JSONArray& commands = exported["commands"].to_array();
    MNE_COMPARE(commands.size(), registry.size());
    for (const JSONValue& command : commands) {
        const JSONObject& object = command.to_object();
        for (const char* key : {"id", "label", "group", "menu_path", "default_shortcut", "description", "kind", "params", "result", "ui_hints", "when",
                                "enabled", "effects", "apply", "examples", "version", "binding", "source"}) {
            MNE_VERIFY2(object.contains(key), key);
        }
        // Every example is valid against its parameters
        for (const JSONValue& example : object["examples"].to_array()) {
            MNE_VERIFY(check_json_schema(example, object["params"].to_object()).empty());
        }
    }
    MNE_COMPARE(commands.first()["id"].to_string(), std::string_view("app.echo"));
    MNE_COMPARE(commands.first()["default_shortcut"].to_string(), std::string_view("Ctrl+E"));
}

//=============================================================================================================

MNE_TEST_MAIN(TestEngineCommandRegistry, MNE_TEST(schemaValidation), MNE_TEST(entriesAndNotifications), MNE_TEST(invocation), MNE_TEST(admission), MNE_TEST(operationsAdapter), MNE_TEST(deviceControlsAdapter), MNE_TEST(nodeParametersAdapter), MNE_TEST(jsonExport))
