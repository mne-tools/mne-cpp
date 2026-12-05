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
// QT INCLUDES
//=============================================================================================================

#include <QtTest/QtTest>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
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
class TestEngineCommandRegistry : public QObject
{
    Q_OBJECT

private slots:
    void schemaValidation();
    void entriesAndNotifications();
    void invocation();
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
    QVERIFY(check_json_schema(JSONObject{{"n", 3}, {"x", "s"}, {"pair", JSONArray{true, "a"}}, {"list", JSONArray{0.5, 1}}}, schema).empty());
    QVERIFY(check_json_schema(JSONObject{{"n", 3}, {"x", 2.5}}, schema).empty());
    QCOMPARE(check_json_schema(JSONObject{}, schema).size(), std::size_t{1});                   // required
    QCOMPARE(check_json_schema(JSONObject{{"n", 2.5}}, schema).size(), std::size_t{1});         // not an integer
    QCOMPARE(check_json_schema(JSONObject{{"n", 6}}, schema).size(), std::size_t{1});           // maximum
    QCOMPARE(check_json_schema(JSONObject{{"n", -1}}, schema).size(), std::size_t{1});          // minimum
    QCOMPARE(check_json_schema(JSONObject{{"n", 1}, {"y", 1}}, schema).size(), std::size_t{1}); // additional
    QCOMPARE(check_json_schema(JSONObject{{"n", 1}, {"x", true}}, schema).size(), std::size_t{1});
    QCOMPARE(check_json_schema(JSONObject{{"n", 1}, {"pair", JSONArray{"a", "b"}}}, schema).size(), std::size_t{1});
    QCOMPARE(check_json_schema(JSONObject{{"n", 1}, {"pair", JSONArray{true}}}, schema).size(), std::size_t{1});
    QCOMPARE(check_json_schema(JSONObject{{"n", 1}, {"list", JSONArray{2}}}, schema).front(), std::string("/list/0: 2 is above the maximum 1"));
    QCOMPARE(check_json_schema(JSONValue(3), schema).size(), std::size_t{1});
    QCOMPARE(apply_schema_defaults(JSONObject{}, JSONObject{{"properties", JSONObject{{"k", JSONObject{{"default", 7}}}}}})["k"].to_int(), 7);

    // Generated from a parameter description: type, range, options, unit, default
    for (const NodeParameterInfo& info : EvokedStream::parameter_infos()) {
        const JSONObject generated = node_parameter_schema(info);
        QVERIFY(generated.contains("type"));
        QVERIFY2(check_json_schema(parameter_to_json(info.default_value), generated).empty(), info.id.c_str());
    }
    const std::vector<NodeParameterInfo> filter = FilterStream::parameter_infos();
    const JSONObject order = node_parameter_schema(filter[1]);
    QCOMPARE(order["type"].to_string(), std::string_view("integer"));
    QCOMPARE(order["maximum"].to_int(), 16);
    QCOMPARE(node_parameter_schema(filter[0])["enum"].to_array().size(), std::size_t{4});
    QCOMPARE(node_parameter_schema(filter[3])["x-unit"].to_string(), std::string_view("Hz"));
}

//=============================================================================================================

void TestEngineCommandRegistry::entriesAndNotifications()
{
    CommandRegistry registry;
    std::vector<std::uint64_t> seen;
    const std::uint64_t handle = registry.subscribe([&seen](std::uint64_t version) { seen.push_back(version); });
    QVERIFY(registry.add(echo_entry("app.echo")));
    QCOMPARE(registry.add(echo_entry("app.echo")).error().code, EngineErrorCode::InvalidParameter); // taken
    QVERIFY(registry.add(echo_entry("app.echo"), true));                                            // replaced
    CommandEntry broken = echo_entry("app.broken");
    broken.examples.push_back(JSONObject{{"mode", "c"}});
    QCOMPARE(registry.add(broken).error().code, EngineErrorCode::InvalidParameter); // an example off its schema
    QCOMPARE(registry.add(CommandEntry{}).error().code, EngineErrorCode::InvalidParameter);
    std::vector<CommandEntry> batch;
    batch.push_back(echo_entry("devices/a/x"));
    batch.push_back(echo_entry("devices/a/y"));
    batch.push_back(echo_entry("devices/b/x"));
    QVERIFY(registry.add_all(std::move(batch)));
    QCOMPARE(seen, (std::vector<std::uint64_t>{1, 2, 3}));
    QCOMPARE(registry.version(), std::uint64_t{3});
    QCOMPARE(registry.size(), std::size_t{4});

    QCOMPARE(registry.list("devices/a/").size(), std::size_t{2});
    QCOMPARE(registry.list().size(), std::size_t{4});
    QCOMPARE(registry.list_group("Test").size(), std::size_t{4});
    QCOMPARE(registry.find("app.echo")->menu_path, std::string("Tools/Echo"));
    QVERIFY(!registry.find("nope"));
    QCOMPARE(registry.remove_prefix("devices/a/"), std::size_t{2});
    QCOMPARE(registry.remove_prefix("devices/a/"), std::size_t{0});
    QVERIFY(registry.remove("devices/b/x"));
    QVERIFY(!registry.remove("devices/b/x"));
    QCOMPARE(seen.back(), std::uint64_t{5});
    registry.unsubscribe(handle);
    QVERIFY(registry.add(echo_entry("app.other")));
    QCOMPARE(seen.size(), std::size_t{5});
    QCOMPARE(registry.version(), std::uint64_t{6});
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
    QVERIFY(registry.add(std::move(entry)));
    CommandEntry described = echo_entry("app.describe");
    described.handler = nullptr;
    QVERIFY(registry.add(std::move(described)));

    // Defaults are filled in
    const CommandOutcome echoed = registry.invoke("app.echo", JSONObject{{"mode", "a"}});
    QVERIFY(echoed);
    QCOMPARE(echoed->to_object()["count"].to_int(), 2);
    QCOMPARE(registry.invoke("nope").error().code, std::string("unknown_command"));
    QCOMPARE(registry.invoke("app.describe", JSONObject{{"mode", "a"}}).error().code, std::string("not_invocable"));
    const CommandOutcome invalid = registry.invoke("app.echo", JSONObject{{"count", 99}});
    QCOMPARE(invalid.error().code, std::string("invalid_params"));
    QVERIFY(invalid.error().message.find("required") != std::string::npos);
    QVERIFY(invalid.error().message.find("maximum") != std::string::npos);
    QVERIFY(!invalid.error().hint.empty());
    const CommandOutcome failed = registry.invoke("app.echo", JSONObject{{"mode", "b"}, {"count", 9}});
    QCOMPARE(failed.error().code, std::string("failed"));
    QCOMPARE(failed.error().to_json()["hint"].to_string(), std::string_view("fewer"));
    on = false;
    QCOMPARE(registry.invoke("app.echo", JSONObject{{"mode", "a"}}).error().code, std::string("disabled"));
    QCOMPARE(registry.find("app.echo")->to_json()["enabled"].to_bool(), false);

    // Engine errors become codes in snake case with a hint
    const CommandError busy = command_error(EngineError{.code = EngineErrorCode::Busy, .message = "full"});
    QCOMPARE(busy.code, std::string("busy"));
    QVERIFY(!busy.hint.empty());
    QCOMPARE(command_error(EngineError{.code = EngineErrorCode::InvalidParameter, .message = ""}).code, std::string("invalid_parameter"));
    QCOMPARE(effect_names(EffectObserve | EffectWriteFile), (std::vector<std::string>{"observe", "write_file"}));
    QCOMPARE(to_string(CommandKind::Job), std::string_view("job"));
}

//=============================================================================================================

void TestEngineCommandRegistry::operationsAdapter()
{
    CommandRegistry registry;
    Engine engine;
    const auto added = add_operations(registry, OperationRegistry::instance(), engine);
    QVERIFY(added);
    QCOMPARE(*added, OperationRegistry::instance().registered_ops().size());
    QVERIFY(*added > 0);
    const std::optional<CommandEntry> load = registry.find("operations/load_fiff_raw");
    QVERIFY(load);
    QCOMPARE(load->source, std::string("operation"));
    QCOMPARE(load->group, std::string("io"));
    QVERIFY(load->params["properties"]["attributes"]["properties"].to_object().contains("raw_path"));
    // A required attribute missing, then a file that does not exist: structured errors
    QCOMPARE(registry.invoke("operations/load_fiff_raw").error().code, std::string("invalid_params"));
    const CommandOutcome missing = registry.invoke("operations/load_fiff_raw", JSONObject{{"attributes", JSONObject{{"raw_path", "/nonexistent/raw.fif"}}}});
    QVERIFY(!missing);
    QVERIFY(!missing.error().message.empty());
    const CommandOutcome noInput = registry.invoke("operations/filter_bandpass", JSONObject{{"inputs", JSONObject{{"raw_data", "nothing"}}}});
    QVERIFY(noInput.error().code == "unknown_data" || noInput.error().code == "unknown_type"); // no such handle, or no implementation linked
}

//=============================================================================================================

void TestEngineCommandRegistry::deviceControlsAdapter()
{
    auto opened = AcquisitionDevice::open("synthetic://?eeg=2&meg=0&stim=off&realtime=false&duration=1&alpha=0");
    QVERIFY(opened);
    auto device = std::make_shared<AcquisitionDevice>(std::move(*opened));
    CommandRegistry registry;
    const auto added = add_device_controls(registry, "amp", device);
    QVERIFY(added);
    QCOMPARE(*added, device->controls().size());
    const std::optional<CommandEntry> gain = registry.find("devices/amp/gain");
    QVERIFY(gain);
    QCOMPARE(gain->kind, CommandKind::Parameter);
    QCOMPARE(gain->params["properties"]["value"]["maximum"].to_double(), 1000.0);
    QCOMPARE(gain->effects, std::uint32_t{EffectConfigure});
    QCOMPARE(registry.find("devices/amp/samples")->kind, CommandKind::Status);
    const std::optional<CommandEntry> inject = registry.find("devices/amp/inject_event");
    QCOMPARE(inject->kind, CommandKind::Command);
    QCOMPARE(inject->when, std::string("running"));
    QCOMPARE(inject->params["properties"]["arguments"]["prefixItems"].to_array().size(), std::size_t{1});

    // Written and read back through the device's control path; a value out of range never reaches it
    const CommandOutcome written = registry.invoke("devices/amp/gain", JSONObject{{"value", 2.5}});
    QVERIFY2(written, written ? "" : written.error().message.c_str());
    QCOMPARE(written->to_object()["value"].to_double(), 2.5);
    QCOMPARE(registry.invoke("devices/amp/gain")->to_object()["value"].to_double(), 2.5);
    QCOMPARE(registry.invoke("devices/amp/gain", JSONObject{{"value", 5000.0}}).error().code, std::string("invalid_params"));
    QVERIFY(registry.invoke("devices/amp/samples"));
    QCOMPARE(registry.invoke("devices/amp/inject_event", JSONObject{{"arguments", JSONArray{1, 2}}}).error().code, std::string("invalid_params"));
    // Invoked while the device is not running: the device refuses, the registry reports it
    QCOMPARE(registry.invoke("devices/amp/inject_event", JSONObject{{"arguments", JSONArray{7}}}).error().code, std::string("device_error"));

    // Gone with the device
    device.reset();
    QCOMPARE(registry.invoke("devices/amp/gain").error().code, std::string("gone"));
    QCOMPARE(registry.remove_prefix("devices/amp/"), *added);
    QCOMPARE(add_device_controls(registry, "x", nullptr).error().code, EngineErrorCode::InvalidParameter);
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
    QVERIFY(compiled);
    auto executor = std::make_shared<BlockExecutor>(*compiled);
    CommandRegistry registry;
    const auto added = add_node_parameters(registry, executor);
    QVERIFY(added);
    QCOMPARE(registry.list("pipeline/filter/").size(), FilterStream::parameter_infos().size());
    QCOMPARE(registry.list("pipeline/average/").size(), EvokedStream::parameter_infos().size() + 1);
    const std::optional<CommandEntry> hfreq = registry.find("pipeline/filter/h_freq");
    QVERIFY(hfreq);
    QCOMPARE(hfreq->apply, ParameterApply::BlockBoundary);
    QVERIFY(hfreq->params["properties"].to_object().contains("at"));
    QCOMPARE(hfreq->ui_hints["widget"].to_string(), std::string_view("slider"));
    QCOMPARE(registry.find("pipeline/average/post_stim")->apply, ParameterApply::Restart);

    // A change through the registry goes through the mailbox and is committed at the sample asked for
    const CommandOutcome set = registry.invoke("pipeline/filter/h_freq", JSONObject{{"value", 30}, {"at", 25}});
    QVERIFY2(set, set ? "" : set.error().message.c_str());
    QCOMPARE(set->to_object()["value"].to_double(), 30.0);
    QCOMPARE(set->to_object()["apply"].to_string(), std::string_view("block_boundary"));
    QVERIFY(executor->run({.max_blocks = 10}));
    const std::vector<ParameterCommit> commits = executor->retire_parameters();
    QCOMPARE(commits.size(), std::size_t{1});
    QCOMPARE(commits.front().sample, std::uint64_t{30});
    QCOMPARE(registry.invoke("pipeline/filter/h_freq")->to_object()["value"].to_double(), 30.0);
    QCOMPARE(registry.invoke("pipeline/filter/h_freq", JSONObject{{"value", 900.0}}).error().code, std::string("invalid_parameter"));
    QCOMPARE(registry.invoke("pipeline/filter/h_freq", JSONObject{{"value", 20.0}, {"at", "later"}}).error().code, std::string("invalid_params"));
    QCOMPARE(registry.invoke("pipeline/filter/type", JSONObject{{"value", "comb"}}).error().code, std::string("invalid_params"));

    // A restart parameter through the registry: a rebuilt graph, swapped in when the executor runs next
    QVERIFY(registry.invoke("pipeline/average/post_stim", JSONObject{{"value", 30}}));
    QVERIFY(executor->run({.max_blocks = 10}));
    QCOMPARE(executor->stats().swaps, std::uint64_t{1});
    QCOMPARE(registry.invoke("pipeline/average/post_stim")->to_object()["value"].to_int(), 30);

    // The published result as a status entry
    QVERIFY(executor->run({.max_blocks = 10}));
    const CommandOutcome result = registry.invoke("pipeline/average/results/evoked");
    QVERIFY2(result, result ? "" : result.error().message.c_str());
    QCOMPARE(result->to_object()["kind"].to_string(), std::string_view("evoked"));
    QVERIFY(result->to_object()["version"].to_int() > 0);
    QVERIFY(check_json_schema(*result, registry.find("pipeline/average/results/evoked")->result).empty());

    executor.reset();
    QCOMPARE(registry.invoke("pipeline/filter/h_freq").error().code, std::string("gone"));
    QCOMPARE(registry.invoke("pipeline/average/results/evoked").error().code, std::string("gone"));
    QCOMPARE(add_node_parameters(registry, nullptr).error().code, EngineErrorCode::InvalidGraph);
}

//=============================================================================================================

void TestEngineCommandRegistry::jsonExport()
{
    CommandRegistry registry;
    Engine engine;
    QVERIFY(registry.add(echo_entry("app.echo")));
    QVERIFY(add_operations(registry, OperationRegistry::instance(), engine));
    const JSONObject exported = registry.to_json();
    QCOMPARE(exported["schema"].to_string(), std::string_view("mne-cpp.command-registry/1"));
    const JSONArray& commands = exported["commands"].to_array();
    QCOMPARE(commands.size(), registry.size());
    for (const JSONValue& command : commands) {
        const JSONObject& object = command.to_object();
        for (const char* key : {"id", "label", "group", "menu_path", "default_shortcut", "description", "kind", "params", "result", "ui_hints", "when",
                                "enabled", "effects", "apply", "examples", "version", "binding", "source"}) {
            QVERIFY2(object.contains(key), key);
        }
        // Every example is valid against its parameters
        for (const JSONValue& example : object["examples"].to_array()) {
            QVERIFY(check_json_schema(example, object["params"].to_object()).empty());
        }
    }
    QCOMPARE(commands.first()["id"].to_string(), std::string_view("app.echo"));
    QCOMPARE(commands.first()["default_shortcut"].to_string(), std::string_view("Ctrl+E"));
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestEngineCommandRegistry)
#include "test_engine_command_registry.moc"
