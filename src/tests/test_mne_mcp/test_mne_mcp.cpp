//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_mcp.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests of mne_mcp, the MCP gateway: the protocol over stdio (both eras) against fake applications in this
 *           process, and an agent session against the MNE Scan acquisition service whose changes end up annotated in
 *           the recording.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/json.h>
#include <mne/base/process.h>
#include <mne/base/string_utils.h>
#include <mne/core/annotations.h>
#include <mne/engine/application_instance.h>
#include <mne/engine/command_registry.h>
#include <mne/engine/control_channel.h>
#include <mne/io/fiff/fiff_stream.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr const char* kModern = "2026-07-28";

/** @return The folder of the executables next to the tests. */
std::filesystem::path bin_dir()
{
#if defined(_WIN32)
    return path_from_utf8(QCoreApplication::applicationDirPath().toStdString());
#else
    return path_from_utf8(QCoreApplication::applicationDirPath().toStdString()) / ".." / "bin";
#endif
}

/** @return An executable of MNE-CPP. */
std::filesystem::path executable(std::string_view name)
{
#if defined(_WIN32)
    return bin_dir() / (std::string(name) + ".exe");
#else
    return bin_dir() / std::string(name);
#endif
}

/** @return Compact JSON of an object. */
std::string text_of(const JSONObject& object)
{
    return JSONDocument(object).to_json(JSONDocument::Compact);
}

/** @return The _meta of a modern request. */
JSONObject modern_meta(std::string_view version = kModern)
{
    return JSONObject{{"io.modelcontextprotocol/protocolVersion", version},
                      {"io.modelcontextprotocol/clientCapabilities", JSONObject()},
                      {"io.modelcontextprotocol/clientInfo", JSONObject{{"name", "test_mne_mcp"}, {"version", "1"}}}};
}

/** @return The schema of an object with these properties. */
JSONObject object_schema(JSONObject properties, const std::vector<std::string>& required = {})
{
    JSONObject schema{{"type", "object"}, {"properties", std::move(properties)}, {"additionalProperties", false}};
    if (!required.empty()) {
        schema.insert("required", JSONArray::from_string_list(required));
    }
    return schema;
}

/** @return A registry entry. */
CommandEntry make_entry(std::string id, CommandKind kind, std::uint32_t effects, JSONObject params, CommandEntry::Handler handler)
{
    CommandEntry made;
    made.id = std::move(id);
    made.label = made.id;
    made.description = "Test entry " + made.id + ".";
    made.kind = kind;
    made.effects = effects;
    made.params = std::move(params);
    made.result = JSONObject{{"type", "object"}};
    made.handler = std::move(handler);
    return made;
}

/**
 * An application with a control channel in this process, as mne_mcp finds it: a registry with a few commands of
 * MNE Scan's shape, a ControlServer and an instance file.
 */
class FakeApplication
{
public:
    explicit FakeApplication(std::string application)
    : m_application(std::move(application))
    {
        add_entries();
        ControlServer::Options options;
        options.application = m_application;
        options.version = "3.0.0";
        auto started = ControlServer::start(m_registry, options);
        if (!started) {
            return;
        }
        m_server = std::move(*started);
        m_server->set_change_listener([this](const ControlChange& change) {
            const std::lock_guard lock(m_mutex);
            m_changes.push_back(change);
        });
        m_instance.application = m_application;
        m_instance.version = "3.0.0";
        m_instance.pid = current_process_id();
        m_instance.host = m_server->address();
        m_instance.port = m_server->port();
        m_instance.token = m_server->token();
        m_instance.setup = "fake";
        std::ignore = write_instance_file(m_instance);
    }

    ~FakeApplication()
    {
        close();
    }

    FakeApplication(const FakeApplication&) = delete;
    FakeApplication& operator=(const FakeApplication&) = delete;
    FakeApplication(FakeApplication&&) = delete;
    FakeApplication& operator=(FakeApplication&&) = delete;

    /** Removes the instance file and closes the channel. */
    void close()
    {
        if (m_server) {
            remove_instance_file(m_instance);
            m_server->stop();
            m_server.reset();
        }
    }

    [[nodiscard]] bool ok() const
    {
        return m_server != nullptr && !m_instance.file.empty();
    }

    [[nodiscard]] std::string id() const
    {
        return std::format("{}-{}", m_application, m_instance.pid);
    }

    [[nodiscard]] ControlServer& server()
    {
        return *m_server;
    }

    [[nodiscard]] CommandRegistry& registry()
    {
        return m_registry;
    }

    /** @return The changes agents made. */
    [[nodiscard]] std::vector<ControlChange> agent_changes() const
    {
        const std::lock_guard lock(m_mutex);
        std::vector<ControlChange> changes;
        std::ranges::copy_if(m_changes, std::back_inserter(changes), [](const ControlChange& change) { return change.client.kind == ControlClientKind::Agent; });
        return changes;
    }

    std::atomic<bool> running{false};
    std::atomic<double> gain{1.0};
    std::atomic<double> cutoff{40.0};

private:
    void add_entries()
    {
        const JSONObject none = object_schema(JSONObject());
        std::ignore = m_registry.add(make_entry("observe.status", CommandKind::Status, EffectObserve, none, [this](const JSONObject&) -> CommandOutcome {
            return JSONValue(JSONObject{{"state", running.load() ? "running" : "ready"},
                                        {"run", JSONObject{{"seconds", running.load() ? 12.5 : 0.0}}},
                                        {"recording", JSONObject{{"state", "idle"}}}});
        }));
        std::ignore = m_registry.add(make_entry("observe.events", CommandKind::Status, EffectObserve,
                                                object_schema(JSONObject{{"after", JSONObject{{"type", "integer"}}}, {"limit", JSONObject{{"type", "integer"}}}}),
                                                [](const JSONObject&) -> CommandOutcome {
                                                    JSONArray events;
                                                    for (int i = 0; i < 150; ++i) {
                                                        events.append(JSONObject{{"sequence", i}, {"text", std::string(6000, 'x')}});
                                                    }
                                                    return JSONValue(JSONObject{{"events", events}});
                                                }));
        std::ignore = m_registry.add(make_entry("observe.alerts", CommandKind::Status, EffectObserve, none, [](const JSONObject&) -> CommandOutcome {
            JSONArray alerts;
            for (int i = 0; i < 25; ++i) {
                alerts.append(JSONObject{{"sequence", i}, {"severity", "medium"}});
            }
            return JSONValue(JSONObject{{"alerts", alerts}, {"last", 25}});
        }));
        std::ignore = m_registry.add(make_entry("observe.results", CommandKind::Status, EffectObserve, none, [](const JSONObject&) -> CommandOutcome {
            return JSONValue(JSONObject{{"average", JSONObject{{"evoked", JSONObject{{"nave", 40}}}}}});
        }));
        CommandEntry start = make_entry("scan.start", CommandKind::Instant, EffectAcquire, none, [this](const JSONObject&) -> CommandOutcome {
            running.store(true);
            return JSONValue(JSONObject{{"state", "running"}});
        });
        start.label = "Start acquisition";
        start.when = "ready|stopped";
        std::ignore = m_registry.add(std::move(start));
        CommandEntry marker = make_entry("marker.add", CommandKind::Instant, EffectRecord,
                                         object_schema(JSONObject{{"label", JSONObject{{"type", "string"}, {"description", "Its text."}}},
                                                                  {"code", JSONObject{{"type", "integer"}, {"minimum", 0}}}},
                                                       {"label"}),
                                         [](const JSONObject& params) -> CommandOutcome { return JSONValue(JSONObject{{"text", params["label"]}}); });
        marker.description = "Adds a marker to the event log and the recording.";
        marker.examples = {JSONObject{{"label", "eyes closed"}, {"code", 1}}};
        std::ignore = m_registry.add(std::move(marker));
        std::ignore = m_registry.add(make_entry("setup.load", CommandKind::Dialog, EffectConfigure,
                                                object_schema(JSONObject{{"file", JSONObject{{"type", "string"}}}}, {"file"}),
                                                [](const JSONObject& params) -> CommandOutcome { return JSONValue(JSONObject{{"setup", params["file"]}}); }));
        std::ignore = m_registry.add(make_entry("device.open", CommandKind::Dialog, EffectConfigure, object_schema(JSONObject{{"name", JSONObject{{"type", "string"}}}}),
                                                [this](const JSONObject& params) -> CommandOutcome {
                                                    const std::string name = params["name"].to_std_string();
                                                    CommandEntry control = make_entry("devices/" + name + "/gain", CommandKind::Parameter, EffectConfigure,
                                                                                      object_schema(JSONObject{{"value", JSONObject{{"type", "number"}}}}),
                                                                                      [this](const JSONObject& values) -> CommandOutcome {
                                                                                          if (values.contains("value")) {
                                                                                              gain.store(values["value"].to_double());
                                                                                          }
                                                                                          return JSONValue(JSONObject{{"value", gain.load()}});
                                                                                      });
                                                    control.source = "device";
                                                    std::ignore = m_registry.add(std::move(control), true);
                                                    return JSONValue(JSONObject{{"name", name}});
                                                }));
        CommandEntry parameter = make_entry("pipeline/filter/h_freq", CommandKind::Parameter, EffectConfigure,
                                            object_schema(JSONObject{{"value", JSONObject{{"type", "number"}}}, {"at", JSONObject{{"type", "string"}}}}),
                                            [this](const JSONObject& params) -> CommandOutcome {
                                                if (params.contains("value")) {
                                                    cutoff.store(params["value"].to_double());
                                                }
                                                return JSONValue(JSONObject{{"value", cutoff.load()}});
                                            });
        parameter.source = "pipeline";
        std::ignore = m_registry.add(std::move(parameter));
    }

    std::string m_application;
    CommandRegistry m_registry;
    std::unique_ptr<ControlServer> m_server;
    ApplicationInstance m_instance;
    mutable std::mutex m_mutex;
    std::vector<ControlChange> m_changes;
};

/** mne_mcp in a process of its own, spoken to over its standard input and output. */
class Gateway
{
public:
    Gateway() = default;

    ~Gateway()
    {
        if (m_process.state() != QProcess::NotRunning) {
            m_process.kill();
            m_process.waitForFinished(5000);
        }
    }

    Gateway(const Gateway&) = delete;
    Gateway& operator=(const Gateway&) = delete;
    Gateway(Gateway&&) = delete;
    Gateway& operator=(Gateway&&) = delete;

    [[nodiscard]] bool start(const QStringList& arguments = {})
    {
        m_process.start(QString::fromStdString(executable("mne_mcp").string()), arguments);
        return m_process.waitForStarted(10000);
    }

    /** Writes one line as it is. */
    void send_line(const std::string& line)
    {
        m_process.write(QByteArray::fromStdString(line + "\n"));
        m_process.waitForBytesWritten(5000);
    }

    /** Sends a request; @return its id. */
    std::int64_t send(std::string_view method, JSONObject params, bool modern = true)
    {
        if (modern) {
            JSONObject meta = params["_meta"].to_object(JSONObject());
            for (const auto& [key, value] : modern_meta()) {
                if (!meta.contains(key)) {
                    meta.insert(key, value);
                }
            }
            params.insert("_meta", meta);
        }
        const std::int64_t id = m_nextId++;
        send_line(text_of(JSONObject{{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", params}}));
        return id;
    }

    /** Sends a notification. */
    void notify(std::string_view method, const JSONObject& params)
    {
        send_line(text_of(JSONObject{{"jsonrpc", "2.0"}, {"method", method}, {"params", params}}));
    }

    /** @return The first message received that @p match accepts, waiting up to @p timeout; an empty object if none came. */
    JSONObject wait_for(const std::function<bool(const JSONObject&)>& match, std::chrono::milliseconds timeout = 30s)
    {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        for (;;) {
            take_lines();
            for (auto it = m_messages.begin(); it != m_messages.end(); ++it) {
                if (match(*it)) {
                    JSONObject found = *it;
                    m_messages.erase(it);
                    return found;
                }
            }
            if (std::chrono::steady_clock::now() >= deadline || m_process.state() == QProcess::NotRunning) {
                return {};
            }
            m_process.waitForReadyRead(50);
        }
    }

    /** @return The response to request @p id. */
    JSONObject response(std::int64_t id, std::chrono::milliseconds timeout = 30s)
    {
        return wait_for([id](const JSONObject& message) { return message["id"].to_integer(-1) == id && !message.contains("method"); }, timeout);
    }

    /** @return The response to a request. */
    JSONObject request(std::string_view method, JSONObject params = {}, bool modern = true)
    {
        return response(send(method, std::move(params), modern));
    }

    /** @return The result of tools/call. */
    JSONObject call(std::string_view tool, const JSONObject& arguments)
    {
        return request("tools/call", JSONObject{{"name", tool}, {"arguments", arguments}})["result"].to_object();
    }

    /** @return A notification of @p method, waiting up to @p timeout. */
    JSONObject notification(std::string_view method, std::chrono::milliseconds timeout = 30s)
    {
        return wait_for([method](const JSONObject& message) { return message["method"].to_string() == method; }, timeout);
    }

    /** Closes standard input; @return the exit code, or -1. */
    int finish()
    {
        m_process.closeWriteChannel();
        if (!m_process.waitForFinished(60000)) {
            return -1;
        }
        take_lines();
        return m_process.exitStatus() == QProcess::NormalExit ? m_process.exitCode() : -1;
    }

private:
    void take_lines()
    {
        m_buffer += m_process.readAllStandardOutput().toStdString();
        for (std::size_t end = m_buffer.find('\n'); end != std::string::npos; end = m_buffer.find('\n')) {
            const JSONDocument document = JSONDocument::from_json(std::string_view(m_buffer).substr(0, end));
            m_buffer.erase(0, end + 1);
            m_messages.push_back(document.is_object() ? document.object() : JSONObject{{"invalid", true}});
        }
    }

    QProcess m_process;
    std::string m_buffer;
    std::vector<JSONObject> m_messages;
    std::int64_t m_nextId = 1;
};

/** @brief A finished run of mne_mcp with its exit code and output. */
struct ToolRun
{
    int exit_code = -1;
    std::string out;
    std::string err;
};

ToolRun run_tool(const QStringList& arguments)
{
    QProcess process;
    process.start(QString::fromStdString(executable("mne_mcp").string()), arguments);
    process.closeWriteChannel();
    ToolRun run;
    if (!process.waitForFinished(60000)) {
        process.kill();
        process.waitForFinished();
        return run;
    }
    run.exit_code = process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
    run.out = process.readAllStandardOutput().toStdString();
    run.err = process.readAllStandardError().toStdString();
    return run;
}

/** @return The tool of a tools/list result called @p name, or an empty object. */
JSONObject tool_named(const JSONArray& tools, std::string_view name)
{
    for (const JSONValue& tool : tools) {
        if (tool["name"].to_string() == name) {
            return tool.to_object();
        }
    }
    return {};
}

/** @return Whether an annotation of the file contains @p text. */
bool annotated(const Annotations& annotations, std::string_view text)
{
    return std::ranges::any_of(annotations, [&](const Annotation& annotation) { return annotation.description.find(text) != std::string::npos; });
}

/** @return The error code in a tools/call result. */
std::string error_code(const JSONObject& result)
{
    return result["structuredContent"]["error"]["code"].to_std_string();
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestMneMcp
 *
 * @brief Tests mne_mcp over stdio against fake applications and against the MNE Scan service.
 */
class TestMneMcp : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void commandLine();
    void listsToolsWithoutApplications();
    void checksProtocolVersionsAndMessages();
    void servesTheInitializeHandshake();
    void generatesToolsFromTheRegistry();
    void observesAndIsRefusedUntilGranted();
    void addressesControlsParametersAndCommands();
    void reportsRegistryChangesAndResourceUpdates();
    void waitsAndCancels();
    void choosesAmongSeveralApplications();
    void remembersRegistries();
    void agentControlsTheScanService();

private:
    [[nodiscard]] static std::filesystem::path resources();

    QTemporaryDir m_settings;
    QTemporaryDir m_dir;
};

//=============================================================================================================

std::filesystem::path TestMneMcp::resources()
{
    return path_from_utf8(QCoreApplication::applicationDirPath().toStdString()) / ".." / "resources";
}

//=============================================================================================================

void TestMneMcp::initTestCase()
{
    QVERIFY(m_settings.isValid());
    QVERIFY(m_dir.isValid());
    qputenv("MNE_CPP_SETTINGS_DIR", m_settings.path().toUtf8());
    if (!std::filesystem::exists(executable("mne_mcp"))) {
        QSKIP("mne_mcp is not built");
    }
}

//=============================================================================================================

void TestMneMcp::init()
{
    // Every case starts without remembered registries
    std::error_code error;
    std::filesystem::remove_all(path_from_utf8(m_settings.path().toStdString()) / "mcp", error);
}

//=============================================================================================================

void TestMneMcp::commandLine()
{
    const ToolRun help = run_tool({"--help"});
    QCOMPARE(help.exit_code, 0);
    QVERIFY(help.out.find("mne_mcp") != std::string::npos);
    QVERIFY(help.out.find("--list-tools") != std::string::npos);
    const ToolRun version = run_tool({"--version"});
    QCOMPARE(version.exit_code, 0);
    QVERIFY(version.out.find(MNE_CPP_VERSION) != std::string::npos);
    QCOMPARE(run_tool({"--colour"}).exit_code, 2);
    QCOMPARE(run_tool({"extra"}).exit_code, 2);
    QCOMPARE(run_tool({"--poll", "soon"}).exit_code, 2);
    const ToolRun tooFast = run_tool({"--poll", "1"});
    QCOMPARE(tooFast.exit_code, 2);
    QVERIFY(tooFast.err.find("error (usage)") != std::string::npos);
    // Standard input closed at once: the gateway ends cleanly
    QCOMPARE(run_tool({"--no-cache"}).exit_code, 0);
}

//=============================================================================================================

void TestMneMcp::listsToolsWithoutApplications()
{
    const ToolRun run = run_tool({"--list-tools", "--no-cache"});
    QCOMPARE(run.exit_code, 0);
    const JSONArray tools = JSONDocument::from_json(run.out).object()["tools"].to_array();
    std::vector<std::string> names;
    for (const JSONValue& tool : tools) {
        names.push_back(tool["name"].to_std_string());
    }
    QCOMPARE(names, (std::vector<std::string>{"mne_instances", "mne_setup", "mne_device", "mne_pipeline", "mne_acquisition", "mne_observe", "mne_command"}));
    // Without a registry the gateway describes the actions, and their parameters are not constrained yet
    const JSONObject acquisition = tool_named(tools, "mne_acquisition");
    QVERIFY(acquisition["description"].to_string().find("Starts the devices") != std::string::npos);
    QCOMPARE(acquisition["annotations"]["readOnlyHint"].to_bool(true), false);
    QCOMPARE(acquisition["annotations"]["destructiveHint"].to_bool(false), true);
    QCOMPARE(acquisition["annotations"]["openWorldHint"].to_bool(true), false);
    QCOMPARE(tool_named(tools, "mne_observe")["annotations"]["readOnlyHint"].to_bool(false), true);
    QCOMPARE(tool_named(tools, "mne_observe")["annotations"]["idempotentHint"].to_bool(false), true);
    QCOMPARE(tool_named(tools, "mne_instances")["annotations"]["readOnlyHint"].to_bool(true), false);
    QVERIFY(acquisition["inputSchema"]["properties"]["action"]["enum"].to_array().contains(JSONValue("record_start")));
    QVERIFY(acquisition["outputSchema"]["properties"].to_object().contains("result"));

    // No application: an action says how to start one
    Gateway gateway;
    QVERIFY(gateway.start({"--no-cache"}));
    const JSONObject result = gateway.call("mne_observe", JSONObject{{"action", "status"}});
    QCOMPARE(result["isError"].to_bool(false), true);
    QCOMPARE(error_code(result), std::string("no_instance"));
    QVERIFY(result["content"][0]["text"].to_string().find("mne_instances") != std::string::npos);
    // mne_instances launch without an mne_scan to start
    Gateway noScan;
    QVERIFY(noScan.start({"--no-cache", "--scan", QString::fromStdString((std::filesystem::path(m_dir.path().toStdString()) / "missing").string())}));
    QCOMPARE(error_code(noScan.call("mne_instances", JSONObject{{"action", "launch"}})), std::string("not_found"));
    QCOMPARE(error_code(noScan.call("mne_instances", JSONObject{{"action", "launch"}, {"application", "mne_browse"}})), std::string("invalid_params"));
    QCOMPARE(noScan.call("mne_instances", JSONObject{{"action", "list"}})["structuredContent"]["result"]["instances"].to_array().size(), std::size_t{0});
    QCOMPARE(gateway.finish(), 0);
    QCOMPARE(noScan.finish(), 0);
}

//=============================================================================================================

void TestMneMcp::checksProtocolVersionsAndMessages()
{
    Gateway gateway;
    QVERIFY(gateway.start({"--no-cache"}));

    const JSONObject discover = gateway.request("server/discover");
    QCOMPARE(discover["result"]["resultType"].to_std_string(), std::string("complete"));
    QCOMPARE(discover["result"]["supportedVersions"][0].to_std_string(), std::string(kModern));
    QVERIFY(discover["result"]["supportedVersions"].to_array().contains(JSONValue("2025-11-25")));
    QCOMPARE(discover["result"]["capabilities"]["tools"]["listChanged"].to_bool(false), true);
    QCOMPARE(discover["result"]["capabilities"]["resources"]["subscribe"].to_bool(false), true);
    QCOMPARE(discover["result"]["_meta"]["io.modelcontextprotocol/serverInfo"]["name"].to_std_string(), std::string("mne-mcp"));
    QVERIFY(discover["result"]["ttlMs"].to_integer() > 0);
    QVERIFY(!discover["result"]["instructions"].to_string().empty());

    // Without the per-request metadata and without initialize
    const JSONObject bare = gateway.request("tools/list", JSONObject(), false);
    QCOMPARE(bare["error"]["code"].to_integer(), std::int64_t{-32602});
    QVERIFY(bare["error"]["data"]["supported"].to_array().contains(JSONValue(kModern)));
    // An unknown version
    const JSONObject old = gateway.request("tools/list", JSONObject{{"_meta", modern_meta("1900-01-01")}}, false);
    QCOMPARE(old["error"]["code"].to_integer(), std::int64_t{-32022});
    QCOMPARE(old["error"]["data"]["requested"].to_std_string(), std::string("1900-01-01"));
    QCOMPARE(old["error"]["data"]["supported"][0].to_std_string(), std::string(kModern));
    // The capabilities are required
    const JSONObject noCapabilities = gateway.request("tools/list", JSONObject{{"_meta", JSONObject{{"io.modelcontextprotocol/protocolVersion", kModern}}}}, false);
    QCOMPARE(noCapabilities["error"]["code"].to_integer(), std::int64_t{-32602});
    // ping needs nothing; removed or unknown methods are not found
    QCOMPARE(gateway.request("ping", JSONObject(), false)["result"]["resultType"].to_std_string(), std::string("complete"));
    QCOMPARE(gateway.request("prompts/list")["error"]["code"].to_integer(), std::int64_t{-32601});

    // Malformed messages
    gateway.send_line("{not json");
    QVERIFY(gateway.wait_for([](const JSONObject& m) { return m["error"]["code"].to_integer() == -32700; })["id"].is_null());
    gateway.send_line(R"([{"jsonrpc":"2.0","id":90,"method":"ping"}])");
    QVERIFY(gateway.wait_for([](const JSONObject& m) { return m["error"]["code"].to_integer() == -32600; })["id"].is_null());
    gateway.send_line(R"({"jsonrpc":"2.0","id":91})");
    QCOMPARE(gateway.response(91)["error"]["code"].to_integer(), std::int64_t{-32600});
    gateway.send_line(R"({"jsonrpc":"2.0","id":92,"method":"ping","params":[1]})");
    QCOMPARE(gateway.response(92)["error"]["code"].to_integer(), std::int64_t{-32602});
    gateway.send_line(R"({"jsonrpc":"1.0","id":93,"method":"ping"})");
    QCOMPARE(gateway.response(93)["error"]["code"].to_integer(), std::int64_t{-32600});
    gateway.send_line(R"({"jsonrpc":"2.0","id":null,"method":"ping"})");
    QVERIFY(!gateway.wait_for([](const JSONObject& m) { return m["error"]["code"].to_integer() == -32600; }).empty());
    gateway.send_line(R"({"jsonrpc":"2.0","id":94,"result":{}})");                // a response is ignored
    gateway.send_line(R"({"jsonrpc":"2.0","method":"tools/list","params":[1]})"); // a malformed notification too
    gateway.send_line(R"({"jsonrpc":"2.0","method":"notifications/unknown"})");   // and an unknown one
    gateway.send_line("   ");
    // tools/call and resources/read need their names
    QCOMPARE(gateway.request("tools/call", JSONObject{{"arguments", JSONObject()}})["error"]["code"].to_integer(), std::int64_t{-32602});
    QCOMPARE(gateway.request("resources/read", JSONObject())["error"]["code"].to_integer(), std::int64_t{-32602});
    QCOMPARE(gateway.request("tools/call", JSONObject{{"name", "mne_nothing"}})["error"]["code"].to_integer(), std::int64_t{-32602});
    QCOMPARE(gateway.request("resources/read", JSONObject{{"uri", "mne://nothing"}})["error"]["code"].to_integer(), std::int64_t{-32602});
    QCOMPARE(gateway.request("resources/read", JSONObject{{"uri", "mne://instances/x"}})["error"]["code"].to_integer(), std::int64_t{-32602});
    QCOMPARE(gateway.request("resources/read", JSONObject{{"uri", "mne://instances/none-1/status"}})["error"]["code"].to_integer(), std::int64_t{-32602});
    QCOMPARE(gateway.request("resources/subscribe", JSONObject())["error"]["code"].to_integer(), std::int64_t{-32602});
    QCOMPARE(gateway.request("resources/templates/list")["result"]["resourceTemplates"].to_array().size(), std::size_t{3});
    QCOMPARE(gateway.finish(), 0);
}

//=============================================================================================================

void TestMneMcp::servesTheInitializeHandshake()
{
    FakeApplication application("mne_fake");
    QVERIFY(application.ok());
    Gateway gateway;
    QVERIFY(gateway.start({"--no-cache", "--poll", "50"}));
    const JSONObject initialized = gateway.request(
        "initialize", JSONObject{{"protocolVersion", "2025-06-18"}, {"capabilities", JSONObject()}, {"clientInfo", JSONObject{{"name", "legacy"}, {"version", "1"}}}},
        false);
    QCOMPARE(initialized["result"]["protocolVersion"].to_std_string(), std::string("2025-06-18"));
    QCOMPARE(initialized["result"]["serverInfo"]["name"].to_std_string(), std::string("mne-mcp"));
    QCOMPARE(initialized["result"]["capabilities"]["tools"]["listChanged"].to_bool(false), true);
    gateway.notify("notifications/initialized", JSONObject());
    // From now on requests need no metadata
    QCOMPARE(gateway.request("tools/list", JSONObject(), false)["result"]["tools"].to_array().size(), std::size_t{7});
    QCOMPARE(gateway.request("ping", JSONObject(), false)["result"]["resultType"].to_std_string(), std::string("complete"));
    const std::string status = std::format("mne://instances/{}/status", application.id());
    QVERIFY(gateway.request("resources/subscribe", JSONObject{{"uri", status}}, false).contains("result"));
    // An earlier client gets the notifications without a subscription id
    application.server().publish("observe.status", JSONObject{{"state", "ready"}});
    const JSONObject updated = gateway.notification("notifications/resources/updated");
    QCOMPARE(updated["params"]["uri"].to_std_string(), status);
    QVERIFY(!updated["params"].to_object().contains("_meta"));
    std::ignore = application.registry().add(make_entry("devices/eeg/impedance", CommandKind::Status, EffectObserve, object_schema(JSONObject()),
                                                        [](const JSONObject&) -> CommandOutcome { return JSONValue(JSONObject{{"value", 5}}); }));
    QVERIFY(!gateway.notification("notifications/tools/list_changed").empty());
    QVERIFY(gateway.request("resources/unsubscribe", JSONObject{{"uri", status}}, false).contains("result"));
    // An unknown version falls back to the newest earlier revision
    Gateway other;
    QVERIFY(other.start({"--no-cache"}));
    QCOMPARE(other.request("initialize", JSONObject{{"protocolVersion", "1999-01-01"}}, false)["result"]["protocolVersion"].to_std_string(), std::string("2025-11-25"));
    QCOMPARE(gateway.finish(), 0);
    QCOMPARE(other.finish(), 0);
}

//=============================================================================================================

void TestMneMcp::generatesToolsFromTheRegistry()
{
    FakeApplication application("mne_fake");
    QVERIFY(application.ok());
    Gateway gateway;
    QVERIFY(gateway.start({"--no-cache"}));
    const JSONObject listed = gateway.request("tools/list");
    QCOMPARE(listed["result"]["resultType"].to_std_string(), std::string("complete"));
    QCOMPARE(listed["result"]["cacheScope"].to_std_string(), std::string("private"));
    const JSONArray tools = listed["result"]["tools"].to_array();
    // Only what the registry offers: no workspace, presets or recording commands here
    const JSONObject setup = tool_named(tools, "mne_setup");
    QCOMPARE(setup["inputSchema"]["properties"]["action"]["enum"].to_array(), JSONArray{"load"});
    QCOMPARE(setup["inputSchema"]["properties"]["file"]["type"].to_std_string(), std::string("string"));
    QCOMPARE(setup["inputSchema"]["additionalProperties"].to_bool(true), false);
    const JSONObject acquisition = tool_named(tools, "mne_acquisition");
    QCOMPARE(acquisition["inputSchema"]["properties"]["action"]["enum"].to_array(), (JSONArray{"start", "annotate"}));
    const std::string description = acquisition["description"].to_std_string();
    QVERIFY2(description.find("Adds a marker to the event log and the recording.") != std::string::npos, description.c_str());
    QVERIFY(description.find("Parameters: code, label*") != std::string::npos);
    QVERIFY(description.find(R"(Example: {"action":"annotate","code":1,"label":"eyes closed"})") != std::string::npos);
    QVERIFY(description.find("when ready|stopped") != std::string::npos);
    QVERIFY(description.find("refused until the operator") != std::string::npos);
    // A property of only some actions names them
    QVERIFY(acquisition["inputSchema"]["properties"]["label"]["description"].to_string().find("(action annotate)") != std::string::npos);
    QCOMPARE(acquisition["annotations"]["destructiveHint"].to_bool(false), true);
    QCOMPARE(acquisition["annotations"]["idempotentHint"].to_bool(true), false);
    const JSONObject observe = tool_named(tools, "mne_observe");
    QCOMPARE(observe["annotations"]["readOnlyHint"].to_bool(false), true);
    QVERIFY(observe["inputSchema"]["properties"]["action"]["enum"].to_array().contains(JSONValue("wait")));
    QVERIFY(!observe["inputSchema"]["properties"]["action"]["enum"].to_array().contains(JSONValue("latency")));
    QCOMPARE(observe["outputSchema"]["properties"]["result"]["anyOf"][0]["type"].to_std_string(), std::string("object"));
    // The live node parameters are named in the description of mne_pipeline
    const JSONObject pipeline = tool_named(tools, "mne_pipeline");
    QVERIFY(pipeline["description"].to_string().find("filter/h_freq") != std::string::npos);
    QCOMPARE(pipeline["annotations"]["idempotentHint"].to_bool(false), true);
    // Deterministic: the same list again
    QCOMPARE(gateway.request("tools/list")["result"]["tools"].to_array(), tools);
    QCOMPARE(gateway.finish(), 0);
}

//=============================================================================================================

void TestMneMcp::observesAndIsRefusedUntilGranted()
{
    FakeApplication application("mne_fake");
    QVERIFY(application.ok());
    Gateway gateway;
    QVERIFY(gateway.start({"--no-cache", "--name", "assistant"}));

    const JSONObject listed = gateway.call("mne_instances", JSONObject{{"action", "list"}});
    QCOMPARE(listed["isError"].to_bool(true), false);
    const JSONObject first = listed["structuredContent"]["result"]["instances"][0].to_object();
    QCOMPARE(first["id"].to_std_string(), application.id());
    QCOMPARE(first["access"].to_std_string(), std::string("observe"));
    QCOMPARE(first["connected"].to_bool(false), true);
    QCOMPARE(first["setup"].to_std_string(), std::string("fake"));
    QCOMPARE(error_code(gateway.call("mne_instances", JSONObject{{"action", "nothing"}})), std::string("invalid_params"));

    const JSONObject status = gateway.call("mne_observe", JSONObject{{"action", "status"}});
    QCOMPARE(status["structuredContent"]["result"]["state"].to_std_string(), std::string("ready"));
    QCOMPARE(status["structuredContent"]["instance"].to_std_string(), application.id());
    QCOMPARE(status["structuredContent"]["command"].to_std_string(), std::string("observe.status"));
    QVERIFY(status["content"][0]["text"].to_string().find(R"("state":"ready")") != std::string::npos);

    // Long lists and texts are shortened unless the full detail is asked for
    const JSONObject events = gateway.call("mne_observe", JSONObject{{"action", "events"}, {"limit", 5}});
    QCOMPARE(events["structuredContent"]["truncated"].to_bool(false), true);
    QCOMPARE(events["structuredContent"]["result"]["events"].to_array().size(), std::size_t{100});
    QVERIFY(events["structuredContent"]["result"]["events"][0]["text"].to_string().size() < 4010);
    QCOMPARE(gateway.call("mne_observe", JSONObject{{"action", "events"}, {"detail", "summary"}})["structuredContent"]["result"]["events"].to_array().size(),
             std::size_t{10});
    const JSONObject full = gateway.call("mne_observe", JSONObject{{"action", "events"}, {"detail", "full"}});
    QCOMPARE(full["structuredContent"]["result"]["events"].to_array().size(), std::size_t{150});
    QVERIFY(!full["structuredContent"].to_object().contains("truncated"));

    // A parameter of another action, a missing one
    const JSONObject wrong = gateway.call("mne_acquisition", JSONObject{{"action", "start"}, {"file", "x.fif"}});
    QCOMPARE(error_code(wrong), std::string("invalid_params"));
    QVERIFY(wrong["structuredContent"]["error"]["hint"].to_string().find("no parameters") != std::string::npos);
    const JSONObject missing = gateway.call("mne_acquisition", JSONObject{{"action", "annotate"}, {"text", "x"}});
    QVERIFY(missing["structuredContent"]["error"]["hint"].to_string().find("label*") != std::string::npos);

    // Acting is refused, with the way to the grant
    const JSONObject refused = gateway.call("mne_acquisition", JSONObject{{"action", "start"}});
    QCOMPARE(refused["isError"].to_bool(false), true);
    QCOMPARE(error_code(refused), std::string("forbidden"));
    const std::string text = refused["content"][0]["text"].to_std_string();
    QVERIFY2(text.find("grants them to act") != std::string::npos && text.find("control.grant") != std::string::npos, text.c_str());
    QVERIFY(!application.running.load());
    QVERIFY(application.agent_changes().empty());
    // The application's own errors come through with their hints
    const JSONObject invalid = gateway.call("mne_observe", JSONObject{{"action", "events"}, {"limit", "many"}});
    QCOMPARE(error_code(invalid), std::string("invalid_params"));
    QVERIFY(invalid["content"][0]["text"].to_string().find("failed (invalid_params)") != std::string::npos);

    // The operator grants; the gateway sees the access change
    application.server().grant_agents(true);
    QTRY_VERIFY_WITH_TIMEOUT(gateway.call("mne_instances", JSONObject{{"action", "list"}})["structuredContent"]["result"]["instances"][0]["access"].to_string() == "act",
                             20000);
    QCOMPARE(gateway.call("mne_acquisition", JSONObject{{"action", "start"}})["isError"].to_bool(true), false);
    QVERIFY(application.running.load());
    QCOMPARE(gateway.call("mne_acquisition", JSONObject{{"action", "annotate"}, {"label", "agent says"}})["structuredContent"]["result"]["text"].to_std_string(),
             std::string("agent says"));
    // Every change the agent made reached the application with its name and kind
    const std::vector<ControlChange> changes = application.agent_changes();
    QCOMPARE(changes.size(), std::size_t{2});
    QCOMPARE(changes.front().method, std::string("scan.start"));
    QCOMPARE(changes.front().client.name, std::string("assistant"));
    QCOMPARE(changes.back().params["label"].to_std_string(), std::string("agent says"));
    QCOMPARE(gateway.finish(), 0);
}

//=============================================================================================================

void TestMneMcp::addressesControlsParametersAndCommands()
{
    FakeApplication application("mne_fake");
    QVERIFY(application.ok());
    application.server().grant_agents(true);
    Gateway gateway;
    QVERIFY(gateway.start({"--no-cache"}));

    QCOMPARE(gateway.call("mne_device", JSONObject{{"action", "open"}, {"name", "amp"}})["isError"].to_bool(true), false);
    const JSONObject controls = gateway.call("mne_device", JSONObject{{"action", "controls"}});
    QCOMPARE(controls["structuredContent"]["result"]["entries"][0]["id"].to_std_string(), std::string("devices/amp/gain"));
    QCOMPARE(controls["structuredContent"]["result"]["entries"][0]["value"]["type"].to_std_string(), std::string("number"));
    QCOMPARE(gateway.call("mne_device", JSONObject{{"action", "controls"}, {"device", "other"}})["structuredContent"]["result"]["entries"].to_array().size(),
             std::size_t{0});
    const JSONObject set = gateway.call("mne_device", JSONObject{{"action", "set"}, {"device", "amp"}, {"control", "gain"}, {"value", 4.0}});
    QCOMPARE(set["structuredContent"]["result"]["value"].to_double(), 4.0);
    QCOMPARE(gateway.call("mne_device", JSONObject{{"action", "get"}, {"device", "amp"}, {"control", "gain"}})["structuredContent"]["command"].to_std_string(),
             std::string("devices/amp/gain"));
    QCOMPARE(application.gain.load(), 4.0);
    // A parameter takes no arguments; set needs a value; both names are needed
    QCOMPARE(error_code(gateway.call("mne_device", JSONObject{{"action", "invoke"}, {"device", "amp"}, {"control", "gain"}})), std::string("invalid_params"));
    QCOMPARE(error_code(gateway.call("mne_device", JSONObject{{"action", "set"}, {"device", "amp"}, {"control", "gain"}})), std::string("invalid_params"));
    QCOMPARE(error_code(gateway.call("mne_device", JSONObject{{"action", "get"}, {"device", "amp"}})), std::string("invalid_params"));
    QCOMPARE(error_code(gateway.call("mne_device", JSONObject{{"action", "get"}, {"control", "gain"}})), std::string("invalid_params"));

    const JSONObject parameters = gateway.call("mne_pipeline", JSONObject{{"action", "parameters"}, {"node", "filter"}});
    QCOMPARE(parameters["structuredContent"]["result"]["entries"].to_array().size(), std::size_t{1});
    const JSONObject changed = gateway.call("mne_pipeline", JSONObject{{"action", "set"}, {"node", "filter"}, {"parameter", "h_freq"}, {"value", 30.0}, {"at", "now"}});
    QCOMPARE(changed["isError"].to_bool(true), false);
    QCOMPARE(gateway.call("mne_pipeline", JSONObject{{"action", "get"}, {"node", "filter"}, {"parameter", "h_freq"}})["structuredContent"]["result"]["value"].to_double(), 30.0);
    QCOMPARE(error_code(gateway.call("mne_pipeline", JSONObject{{"action", "get"}, {"node", "filter"}, {"parameter", "l_freq"}})), std::string("unknown_command"));

    const JSONObject found = gateway.call("mne_command", JSONObject{{"action", "search"}, {"query", "Test  OBSERVE"}});
    QCOMPARE(found["structuredContent"]["result"]["entries"].to_array().size(), std::size_t{4});
    QCOMPARE(gateway.call("mne_command", JSONObject{{"action", "search"}})["structuredContent"]["result"]["entries"].to_array().size(), application.registry().size());
    const JSONObject described = gateway.call("mne_command", JSONObject{{"action", "describe"}, {"command", "marker.add"}});
    QCOMPARE(described["structuredContent"]["result"]["params"]["required"][0].to_std_string(), std::string("label"));
    QCOMPARE(error_code(gateway.call("mne_command", JSONObject{{"action", "describe"}, {"command", "nothing"}})), std::string("unknown_command"));
    QCOMPARE(error_code(gateway.call("mne_command", JSONObject{{"action", "describe"}})), std::string("invalid_params"));
    const JSONObject ran = gateway.call("mne_command", JSONObject{{"action", "run"}, {"command", "marker.add"}, {"params", JSONObject{{"label", "run"}}}});
    QCOMPARE(ran["structuredContent"]["result"]["text"].to_std_string(), std::string("run"));
    QCOMPARE(error_code(gateway.call("mne_command", JSONObject{{"action", "run"}, {"command", "control.grant"}})), std::string("forbidden"));
    QCOMPARE(error_code(gateway.call("mne_command", JSONObject{{"action", "run"}})), std::string("invalid_params"));

    // Resources: the applications and the observation of each
    QCOMPARE(gateway.request("resources/list")["result"]["resources"].to_array().size(), std::size_t{4});
    const JSONObject instances = gateway.request("resources/read", JSONObject{{"uri", "mne://instances"}});
    QVERIFY(instances["result"]["contents"][0]["text"].to_string().find(application.id()) != std::string::npos);
    const JSONObject alerts = gateway.request("resources/read", JSONObject{{"uri", std::format("mne://instances/{}/alerts", application.id())}});
    const JSONObject alertList = JSONDocument::from_json(alerts["result"]["contents"][0]["text"].to_string()).object();
    QCOMPARE(alertList["alerts"].to_array().size(), std::size_t{20});
    QCOMPARE(alertList["alerts"][0]["sequence"].to_integer(), std::int64_t{5});
    const JSONObject results = gateway.request("resources/read", JSONObject{{"uri", std::format("mne://instances/{}/results", application.id())}});
    QCOMPARE(results["result"]["contents"][0]["mimeType"].to_std_string(), std::string("application/json"));
    QCOMPARE(gateway.finish(), 0);
}

//=============================================================================================================

void TestMneMcp::reportsRegistryChangesAndResourceUpdates()
{
    auto application = std::make_unique<FakeApplication>("mne_fake");
    QVERIFY(application->ok());
    application->server().grant_agents(true);
    Gateway gateway;
    QVERIFY(gateway.start({"--no-cache", "--poll", "50"}));
    QVERIFY(gateway.call("mne_instances", JSONObject{{"action", "list"}})["structuredContent"]["result"]["instances"][0]["connected"].to_bool(false));

    const std::string status = std::format("mne://instances/{}/status", application->id());
    const std::string alerts = std::format("mne://instances/{}/alerts", application->id());
    const std::int64_t listen = gateway.send("subscriptions/listen", JSONObject{{"notifications", JSONObject{{"toolsListChanged", true}, {"resourcesListChanged", true}, {"resourceSubscriptions", JSONArray{status, alerts, status}}}}});
    const JSONObject acknowledged = gateway.notification("notifications/subscriptions/acknowledged");
    QCOMPARE(acknowledged["params"]["_meta"]["io.modelcontextprotocol/subscriptionId"].to_integer(), listen);
    QCOMPARE(acknowledged["params"]["notifications"]["resourceSubscriptions"].to_array().size(), std::size_t{2});
    // A second stream with nothing but tool changes
    const std::int64_t toolsOnly = gateway.send("subscriptions/listen", JSONObject{{"notifications", JSONObject{{"toolsListChanged", true}}}});
    QVERIFY(!gateway.notification("notifications/subscriptions/acknowledged").empty());

    // A device opens: its controls appear in the description of mne_device, and both streams hear of it
    QCOMPARE(gateway.call("mne_device", JSONObject{{"action", "open"}, {"name", "amp"}})["isError"].to_bool(true), false);
    std::set<std::int64_t> streams;
    for (int i = 0; i < 2; ++i) {
        streams.insert(gateway.notification("notifications/tools/list_changed")["params"]["_meta"]["io.modelcontextprotocol/subscriptionId"].to_integer());
    }
    QCOMPARE(streams, (std::set<std::int64_t>{listen, toolsOnly}));
    QVERIFY(tool_named(gateway.request("tools/list")["result"]["tools"].to_array(), "mne_device")["description"].to_string().find("amp/gain") != std::string::npos);

    // Pushed status and alerts update the subscribed resources
    application->server().publish("observe.status", JSONObject{{"state", "running"}});
    QCOMPARE(gateway.notification("notifications/resources/updated")["params"]["uri"].to_std_string(), status);
    application->server().publish("events.appended", JSONObject{{"kind", "alert"}, {"text", "flat channel"}});
    QCOMPARE(gateway.notification("notifications/resources/updated")["params"]["uri"].to_std_string(), alerts);

    // A cancelled stream ends; the application ends, and the list of resources changes
    gateway.notify("notifications/cancelled", JSONObject{{"requestId", toolsOnly}});
    application.reset();
    const JSONObject gone = gateway.notification("notifications/resources/list_changed");
    QCOMPARE(gone["params"]["_meta"]["io.modelcontextprotocol/subscriptionId"].to_integer(), listen);
    QCOMPARE(gateway.request("resources/list")["result"]["resources"].to_array().size(), std::size_t{1});
    // At the end of the input the open stream is closed with a result, the cancelled one is not
    QCOMPARE(gateway.finish(), 0);
    const JSONObject closed = gateway.wait_for([listen](const JSONObject& m) { return m["id"].to_integer(-1) == listen; }, 0ms);
    QCOMPARE(closed["result"]["_meta"]["io.modelcontextprotocol/subscriptionId"].to_integer(), listen);
    QVERIFY(gateway.wait_for([toolsOnly](const JSONObject& m) { return m["id"].to_integer(-1) == toolsOnly; }, 0ms).empty());
}

//=============================================================================================================

void TestMneMcp::waitsAndCancels()
{
    FakeApplication application("mne_fake");
    QVERIFY(application.ok());
    Gateway gateway;
    QVERIFY(gateway.start({"--no-cache"}));

    const JSONObject ready = gateway.call("mne_observe", JSONObject{{"action", "wait"}, {"field", "state"}, {"equals", "ready"}});
    QCOMPARE(ready["structuredContent"]["result"]["met"].to_bool(false), true);
    const JSONObject notYet = gateway.call("mne_observe", JSONObject{{"action", "wait"}, {"field", "run.seconds"}, {"at_least", 10}, {"timeout", 0.3}});
    QCOMPARE(notYet["structuredContent"]["result"]["met"].to_bool(true), false);
    QCOMPARE(notYet["structuredContent"]["result"]["value"].to_double(-1.0), 0.0);
    const JSONObject nowhere = gateway.call("mne_observe", JSONObject{{"action", "wait"}, {"field", "no.such"}, {"equals", 1}, {"timeout", 0}});
    QVERIFY(nowhere["structuredContent"]["result"]["value"].is_null());
    QCOMPARE(error_code(gateway.call("mne_observe", JSONObject{{"action", "wait"}})), std::string("invalid_params"));

    // A long wait, cancelled: no answer to it, and the gateway goes on serving
    const std::int64_t waiting = gateway.send("tools/call", JSONObject{{"name", "mne_observe"}, {"arguments", JSONObject{{"action", "wait"}, {"field", "state"}, {"equals", "never"}, {"timeout", 300}}}});
    QCOMPARE(gateway.request("ping")["result"]["resultType"].to_std_string(), std::string("complete"));
    gateway.notify("notifications/cancelled", JSONObject{{"requestId", waiting}, {"reason", "the user stopped it"}});
    QVERIFY(gateway.response(waiting, 2s).empty());
    QVERIFY(!gateway.request("tools/list").empty());
    // A wait that runs when the input ends is cancelled, too
    std::ignore = gateway.send("tools/call", JSONObject{{"name", "mne_observe"}, {"arguments", JSONObject{{"action", "wait"}, {"equals", "never"}, {"timeout", 300}}}});
    QCOMPARE(gateway.finish(), 0);
}

//=============================================================================================================

void TestMneMcp::choosesAmongSeveralApplications()
{
    FakeApplication one("mne_fake");
    FakeApplication two("mne_other");
    QVERIFY(one.ok() && two.ok());
    Gateway gateway;
    QVERIFY(gateway.start({"--no-cache"}));
    const JSONObject ambiguous = gateway.call("mne_observe", JSONObject{{"action", "status"}});
    QCOMPARE(error_code(ambiguous), std::string("ambiguous_instance"));
    QVERIFY(ambiguous["structuredContent"]["error"]["message"].to_string().find(two.id()) != std::string::npos);
    two.running.store(true);
    QCOMPARE(gateway.call("mne_observe", JSONObject{{"action", "status"}, {"instance", two.id()}})["structuredContent"]["result"]["state"].to_std_string(),
             std::string("running"));
    QCOMPARE(error_code(gateway.call("mne_observe", JSONObject{{"action", "status"}, {"instance", "mne_none-1"}})), std::string("unknown_instance"));
    QCOMPARE(gateway.request("resources/list")["result"]["resources"].to_array().size(), std::size_t{7});
    // An application gone since the last look is reported as such
    two.close();
    QVERIFY(!error_code(gateway.call("mne_observe", JSONObject{{"action", "status"}, {"instance", two.id()}})).empty());
    QCOMPARE(gateway.finish(), 0);
}

//=============================================================================================================

void TestMneMcp::remembersRegistries()
{
    {
        FakeApplication application("mne_fake");
        QVERIFY(application.ok());
        Gateway gateway;
        QVERIFY(gateway.start());
        QCOMPARE(gateway.request("tools/list")["result"]["tools"].to_array().size(), std::size_t{7});
        QCOMPARE(gateway.finish(), 0);
    }
    const std::filesystem::path cache = path_from_utf8(m_settings.path().toStdString()) / "mcp" / "mne_fake.registry.json";
    QVERIFY(std::filesystem::exists(cache));
    // Without a running application the tools are described by the remembered registry, without its live entries
    const ToolRun run = run_tool({"--list-tools"});
    QCOMPARE(run.exit_code, 0);
    const JSONArray tools = JSONDocument::from_json(run.out).object()["tools"].to_array();
    QVERIFY(tool_named(tools, "mne_acquisition")["description"].to_string().find("Adds a marker to the event log and the recording.") != std::string::npos);
    QCOMPARE(tool_named(tools, "mne_acquisition")["inputSchema"]["properties"]["action"]["enum"].to_array(), (JSONArray{"start", "annotate"}));
    QVERIFY(tool_named(tools, "mne_pipeline")["description"].to_string().find("filter/h_freq") == std::string::npos);
    // A broken cache file is skipped
    const std::filesystem::path broken = cache.parent_path() / "mne_broken.registry.json";
    {
        std::ofstream file(broken, std::ios::binary);
        file << "{nothing";
        QVERIFY(file.good());
    }
    QCOMPARE(run_tool({"--list-tools"}).exit_code, 0);
}

//=============================================================================================================

void TestMneMcp::agentControlsTheScanService()
{
    if (!std::filesystem::exists(executable("mne_scan"))) {
        QSKIP("mne_scan is not built");
    }
    const std::filesystem::path raw = resources() / "data" / "mne-cpp-test-data" / "MEG" / "sample" / "sample_audvis_trunc_raw.fif";
    std::error_code error;
    if (!std::filesystem::is_regular_file(raw, error)) {
        QSKIP("mne-cpp-test-data is missing");
    }
    const std::filesystem::path output = std::filesystem::path(m_dir.path().toStdString()) / "recordings";
    Gateway gateway;
    QVERIFY(gateway.start({"--poll", "100"}));
    std::ignore = gateway.send("subscriptions/listen", JSONObject{{"notifications", JSONObject{{"toolsListChanged", true}}}});
    QVERIFY(!gateway.notification("notifications/subscriptions/acknowledged").empty());

    // The agent starts the acquisition service and finds it
    const JSONObject launched = gateway.call("mne_instances", JSONObject{{"action", "launch"}, {"output", output.string()}});
    QVERIFY2(!launched["isError"].to_bool(true), text_of(launched).c_str());
    const std::string id = launched["structuredContent"]["result"]["instance"]["id"].to_std_string();
    QVERIFY(id.starts_with("mne_scan-"));
    const std::int64_t pid = launched["structuredContent"]["result"]["instance"]["pid"].to_integer();

    // The tools now come from MNE Scan's registry
    const JSONArray tools = gateway.request("tools/list")["result"]["tools"].to_array();
    QVERIFY(tool_named(tools, "mne_acquisition")["inputSchema"]["properties"]["action"]["enum"].to_array().contains(JSONValue("record_start")));
    QVERIFY(tool_named(tools, "mne_setup")["description"].to_string().find("setup.load") != std::string::npos);
    // A parameter of several actions keeps what each says about it
    const std::string fileDescription = tool_named(tools, "mne_setup")["inputSchema"]["properties"]["file"]["description"].to_std_string();
    QVERIFY2(fileDescription.find("load: ") != std::string::npos && fileDescription.find("save: ") != std::string::npos, fileDescription.c_str());
    QCOMPARE(tool_named(tools, "mne_observe")["annotations"]["readOnlyHint"].to_bool(false), true);
    QVERIFY(!gateway.notification("notifications/tools/list_changed").empty());

    // Observing is allowed, acting is not
    QCOMPARE(gateway.call("mne_observe", JSONObject{{"action", "status"}})["structuredContent"]["result"]["state"].to_std_string(), std::string("idle"));
    const std::string setup = (resources() / "mne_scan" / "setups" / "mna_scan_auditory.mna").string();
    const std::string uri = "fiff://" + std::filesystem::absolute(raw).lexically_normal().generic_string() + "?realtime=1&loop=1";
    const JSONObject load{{"action", "load"}, {"file", setup}, {"uri", uri}};
    QCOMPARE(error_code(gateway.call("mne_setup", load)), std::string("forbidden"));

    // The operator, e.g. the MNE Scan window, grants agents to act in this session
    const std::vector<ApplicationInstance> services = find_instances("mne_scan");
    const auto service = std::ranges::find(services, pid, &ApplicationInstance::pid);
    QVERIFY(service != services.end());
    auto window = ControlClient::connect(*service, "window", ControlClientKind::Operator);
    QVERIFY2(window, window ? "" : window.error().message.c_str());
    QVERIFY((*window)->call("control.grant"));

    const JSONObject loaded = gateway.call("mne_setup", load);
    QVERIFY2(!loaded["isError"].to_bool(true), text_of(loaded).c_str());
    QVERIFY(!gateway.call("mne_acquisition", JSONObject{{"action", "start"}})["isError"].to_bool(true));
    const JSONObject recording = gateway.call("mne_acquisition", JSONObject{{"action", "record_start"}, {"file", "agent_raw.fif"}});
    QVERIFY2(!recording["isError"].to_bool(true), text_of(recording).c_str());
    const JSONObject recorded = gateway.call("mne_observe", JSONObject{{"action", "wait"}, {"field", "recording.samples"}, {"at_least", 600}, {"timeout", 120}});
    QVERIFY2(recorded["structuredContent"]["result"]["met"].to_bool(false), text_of(recorded).c_str());
    const JSONObject changed = gateway.call("mne_pipeline", JSONObject{{"action", "set"}, {"node", "filter"}, {"parameter", "h_freq"}, {"value", 30.0}});
    QVERIFY2(!changed["isError"].to_bool(true), text_of(changed).c_str());
    QVERIFY(!gateway.call("mne_acquisition", JSONObject{{"action", "annotate"}, {"label", "agent marker"}})["isError"].to_bool(true));
    QCOMPARE(gateway.call("mne_pipeline", JSONObject{{"action", "get"}, {"node", "filter"}, {"parameter", "h_freq"}})["structuredContent"]["result"]["value"].to_double(), 30.0);
    // Results come as summaries, never as data
    QVERIFY(gateway.call("mne_observe", JSONObject{{"action", "results"}})["structuredContent"]["result"].to_object().contains("average"));
    const JSONObject evoked = gateway.call("mne_observe", JSONObject{{"action", "result"}, {"node", "average"}, {"name", "evoked"}});
    QCOMPARE(evoked["structuredContent"]["command"].to_std_string(), std::string("observe.result"));
    QVERIFY(!evoked["structuredContent"]["result"].to_object().contains("data"));
    const JSONObject stopped = gateway.call("mne_acquisition", JSONObject{{"action", "record_stop"}});
    QVERIFY2(!stopped["isError"].to_bool(true), text_of(stopped).c_str());
    const std::string recordedFile = stopped["structuredContent"]["result"]["file"].to_std_string();
    QVERIFY(!gateway.call("mne_acquisition", JSONObject{{"action", "stop"}})["isError"].to_bool(true));

    // Every change the agent made is annotated in the recording, with the agent's name
    FIFFStream stream(path_from_utf8(recordedFile).u16string());
    QVERIFY(stream.open());
    Annotations annotations;
    fiff_int_t origin[2] = {0, 0};
    QVERIFY(stream.read_annotations(stream.dirtree(), annotations, origin));
    QVERIFY(annotated(annotations, "agent 'mne mcp': recording.start"));
    QVERIFY(annotated(annotations, "agent 'mne mcp': pipeline/filter/h_freq"));
    QVERIFY(annotated(annotations, "agent 'mne mcp': marker.add"));
    QVERIFY(annotated(annotations, "agent marker"));

    // The operator ends the service; the gateway notices
    QVERIFY((*window)->call("scan.quit"));
    QTRY_VERIFY_WITH_TIMEOUT(!process_running(pid), 30000);
    QTRY_VERIFY_WITH_TIMEOUT(gateway.call("mne_instances", JSONObject{{"action", "list"}})["structuredContent"]["result"]["instances"].to_array().empty(), 20000);
    QCOMPARE(gateway.finish(), 0);
}

QTEST_GUILESS_MAIN(TestMneMcp)

#include "test_mne_mcp.moc"
