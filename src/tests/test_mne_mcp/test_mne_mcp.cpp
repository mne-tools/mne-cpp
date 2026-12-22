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
 *           process, an agent session against the MNE Scan acquisition service whose changes end up annotated in the
 *           recording, the command-line tools as MCP tools (descriptions, consent, --json results, progress and the
 *           Tasks extension) and ex_viz_application started headless on demand and stopped when idle (D50).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/child_process.h"
#include "../common/mne_test.h"
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/process.h>
#include <mne/base/string_utils.h>
#include <mne/core/annotations.h>
#include <mne/engine/application_instance.h>
#include <mne/engine/command_registry.h>
#include <mne/engine/control_channel.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <cmath>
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
#include <utility>
#include <cstdint>
#include <thread>
#include <system_error>
#include <sstream>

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
    return mne::executable_dir();
#else
    return mne::executable_dir() / ".." / "bin";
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

/** @return The folder of the test, where mne_mcp_fake_tool is built too. */
std::filesystem::path test_dir()
{
    return mne::executable_dir();
}

/** @return The folder of the examples. */
std::filesystem::path examples_dir()
{
#if defined(_WIN32)
    return bin_dir();
#else
    return test_dir() / ".." / "examples";
#endif
}

/** @return The fake tool next to the test. */
std::filesystem::path fake_tool()
{
#if defined(_WIN32)
    return test_dir() / "mne_mcp_fake_tool.exe";
#else
    return test_dir() / "mne_mcp_fake_tool";
#endif
}

/** @return ex_viz_application, plain or in its macOS bundle; empty if it is not built. */
std::filesystem::path viz_application()
{
    const std::filesystem::path dir = examples_dir();
    std::error_code error;
    for (const std::filesystem::path& candidate : {dir / "ex_viz_application", dir / "ex_viz_application.exe",
                                                   dir / "ex_viz_application.app" / "Contents" / "MacOS" / "ex_viz_application"}) {
        if (std::filesystem::is_regular_file(candidate, error)) {
            return candidate;
        }
    }
    return {};
}

/** Waits until @p predicate holds or @p timeout passes; @return whether it held. */
bool eventually(const std::function<bool()>& predicate, std::chrono::milliseconds timeout)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!predicate()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return true;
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
        if (m_process) {
            m_process->kill();
        }
    }

    Gateway(const Gateway&) = delete;
    Gateway& operator=(const Gateway&) = delete;
    Gateway(Gateway&&) = delete;
    Gateway& operator=(Gateway&&) = delete;

    /** Starts the gateway; without @p everything without the command-line tools and the applications of its manifest. */
    [[nodiscard]] bool start(const mne::StringList& arguments = {}, bool everything = false)
    {
        mne::StringList all = arguments;
        if (!everything) {
            all.push_back("--no-tools");
            all.push_back("--no-apps");
        }
        m_process = std::make_unique<mne::test::ChildProcess>(executable("mne_mcp"), all, mne::ProcessOptions{}, mne::test::ChildInput::Writable);
        return m_process->wait_for_started(std::chrono::milliseconds(10000));
    }

    /** Writes one line as it is. */
    void send_line(const std::string& line)
    {
        m_process->write(line + "\n");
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
            // The output seen before it is taken: what arrives meanwhile ends the wait below at once
            const std::size_t seen = m_process->output_size();
            take_lines();
            for (auto it = m_messages.begin(); it != m_messages.end(); ++it) {
                if (match(*it)) {
                    JSONObject found = *it;
                    m_messages.erase(it);
                    return found;
                }
            }
            if (std::chrono::steady_clock::now() >= deadline || !m_process->running()) {
                return {};
            }
            m_process->wait_for_more_output(seen, std::chrono::milliseconds(50));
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
        m_process->close_input();
        if (!m_process->wait_for_finished(std::chrono::milliseconds(60000))) {
            return -1;
        }
        take_lines();
        const mne::ProcessResult result = m_process->result();
        return result.started && !result.crashed && !result.cancelled ? result.exit_code : -1;
    }

private:
    void take_lines()
    {
        const std::string out = m_process->std_out_after(m_read);
        m_buffer += out;
        m_read += out.size();
        for (std::size_t end = m_buffer.find('\n'); end != std::string::npos; end = m_buffer.find('\n')) {
            const JSONDocument document = JSONDocument::from_json(std::string_view(m_buffer).substr(0, end));
            m_buffer.erase(0, end + 1);
            m_messages.push_back(document.is_object() ? document.object() : JSONObject{{"invalid", true}});
        }
    }

    std::unique_ptr<mne::test::ChildProcess> m_process;
    std::size_t m_read = 0; /**< The part of the standard output in m_buffer already. */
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

ToolRun run_tool(const mne::StringList& arguments, bool everything = false, const std::vector<std::pair<std::string, std::string>>& environment = {})
{
    mne::ProcessOptions options;
    options.environment = environment;
    options.timeout = std::chrono::milliseconds(60000);
    mne::StringList all = arguments;
    if (!everything) {
        all.push_back("--no-tools");
        all.push_back("--no-apps");
    }
    // The standard input is empty: closed at once
    const mne::ProcessResult process = mne::run_process(executable("mne_mcp"), all, options);
    ToolRun run;
    if (process.timed_out) {
        return run;
    }
    run.exit_code = process.started && !process.crashed ? process.exit_code : -1;
    run.out = process.std_out;
    run.err = process.std_err;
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
class TestMneMcp
{
public:
    void initTestCase();
    void init();
    void commandLine();
    void configuresClients();
    void listsToolsWithoutApplications();
    void checksProtocolVersionsAndMessages();
    void servesTheInitializeHandshake();
    void generatesToolsFromTheRegistry();
    void observesAndIsRefusedUntilGranted();
    void logsToolCalls();
    void addressesControlsParametersAndCommands();
    void reportsRegistryChangesAndResourceUpdates();
    void waitsAndCancels();
    void choosesAmongSeveralApplications();
    void remembersRegistries();
    void agentControlsTheScanService();
    void describesItselfAndOffersTheTools();
    void refusesToolsWithoutConsent();
    void reportsProgressAndServesTasks();
    void startsApplicationsOnDemand();
    void leavesTheUsersInstanceAlone();
    void reportsBrokenToolsAndApplications();

private:
    [[nodiscard]] static std::filesystem::path resources();

    mne::TemporaryDirectory m_settings;
    mne::TemporaryDirectory m_dir;
};

//=============================================================================================================

std::filesystem::path TestMneMcp::resources()
{
    return mne::executable_dir() / ".." / "resources";
}

//=============================================================================================================

void TestMneMcp::initTestCase()
{
    MNE_VERIFY(m_settings.is_valid());
    MNE_VERIFY(m_dir.is_valid());
    static_cast<void>(mne::test::set_environment("MNE_CPP_SETTINGS_DIR", utf8_from_path(m_settings.path())));
    if (!std::filesystem::exists(executable("mne_mcp"))) {
        MNE_SKIP("mne_mcp is not built");
    }
}

//=============================================================================================================

void TestMneMcp::init()
{
    // Every case starts without remembered registries
    std::error_code error;
    std::filesystem::remove_all(m_settings.path() / "mcp", error);
}

//=============================================================================================================

void TestMneMcp::commandLine()
{
    const ToolRun help = run_tool({"--help"});
    MNE_COMPARE(help.exit_code, 0);
    MNE_VERIFY(help.out.find("mne_mcp") != std::string::npos);
    MNE_VERIFY(help.out.find("--list-tools") != std::string::npos);
    const ToolRun version = run_tool({"--version"});
    MNE_COMPARE(version.exit_code, 0);
    MNE_VERIFY(version.out.find(MNE_CPP_VERSION) != std::string::npos);
    MNE_COMPARE(run_tool({"--colour"}).exit_code, 2);
    MNE_COMPARE(run_tool({"extra"}).exit_code, 2);
    MNE_COMPARE(run_tool({"--poll", "soon"}).exit_code, 2);
    MNE_COMPARE(run_tool({"--idle", "0"}).exit_code, 2);
    MNE_COMPARE(run_tool({"--tool-timeout", "never"}).exit_code, 2);
    MNE_COMPARE(run_tool({"--write-root", (std::filesystem::path(m_dir.path()) / "missing").string()}).exit_code, 2);
    const ToolRun tooFast = run_tool({"--poll", "1"});
    MNE_COMPARE(tooFast.exit_code, 2);
    MNE_VERIFY(tooFast.err.find("error (usage)") != std::string::npos);
    // Standard input closed at once: the gateway ends cleanly
    MNE_COMPARE(run_tool({"--no-cache"}).exit_code, 0);
}

//=============================================================================================================

void TestMneMcp::configuresClients()
{
    // The clients' files in a home folder of the test, never the user's
    const std::filesystem::path home = m_dir.path() / "home";
    std::filesystem::create_directories(home / ".cursor");
    const std::string homeText = utf8_from_path(home);
    const std::vector<std::pair<std::string, std::string>> environment{
        {"HOME", homeText}, {"USERPROFILE", homeText}, {"APPDATA", utf8_from_path(home / "AppData" / "Roaming")}, {"XDG_CONFIG_HOME", utf8_from_path(home / ".config")}};
    const std::filesystem::path cursor = home / ".cursor" / "mcp.json";
    const auto run = [&environment](const mne::StringList& arguments) {
        return run_tool(arguments, false, environment);
    };
    const auto report = [](const ToolRun& done) {
        const JSONDocument document = JSONDocument::from_json(done.out);
        return document.is_object() ? document.object() : JSONObject{};
    };

    ToolRun done = run({"--clients"});
    MNE_COMPARE(done.exit_code, 0);
    JSONObject result = report(done);
    MNE_COMPARE(result["clients"].to_array().size(), std::size_t(5));
    MNE_VERIFY(result["agents"]["allowed"].is_null());

    // A dry run writes nothing; the entry starts this mne_mcp with the roots given
    const std::string root = utf8_from_path(std::filesystem::absolute(m_dir.path()));
    done = run({"--add-to", "cursor", "--write-root", root, "--dry-run"});
    MNE_COMPARE(done.exit_code, 0);
    result = report(done);
    MNE_COMPARE(result["changes"][0]["change"].to_std_string(), std::string("added"));
    MNE_VERIFY(!result["changes"][0]["written"].to_bool() && result["dry_run"].to_bool());
    MNE_VERIFY(!std::filesystem::exists(cursor));

    done = run({"--add-to", "cursor", "--write-root", root});
    MNE_COMPARE(done.exit_code, 0);
    JSONObject written = JSONDocument::from_json(read_text_file(cursor).value_or("")).object();
    MNE_VERIFY(std::filesystem::equivalent(path_from_utf8(written["mcpServers"]["mne"]["command"].to_std_string()), executable("mne_mcp")));
    MNE_COMPARE(written["mcpServers"]["mne"]["args"].to_array().to_string_list(), (std::vector<std::string>{"--write-root", root}));
    done = run({"--add-to", "all", "--write-root", root});
    MNE_COMPARE(done.exit_code, 0);
    MNE_COMPARE(report(done)["changes"][0]["change"].to_std_string(), std::string("unchanged"));
    MNE_COMPARE(report(run({"--clients"}))["clients"].to_array().size(), std::size_t(5));

    MNE_COMPARE(run({"--add-to", "chatgpt"}).exit_code, 2);
    MNE_COMPARE(run({"--agents", "maybe"}).exit_code, 2);
    MNE_COMPARE(run({"--dry-run"}).exit_code, 2);

    // Refusing agents removes the entry, refuses new ones and stops the gateway from serving
    done = run({"--agents", "refuse"});
    MNE_COMPARE(done.exit_code, 0);
    MNE_VERIFY(!JSONDocument::from_json(read_text_file(cursor).value_or("")).object()["mcpServers"].to_object().contains("mne"));
    MNE_VERIFY(std::filesystem::exists(path_from_utf8(utf8_from_path(cursor) + ".mne-cpp.bak")));
    done = run({"--add-to", "cursor"});
    MNE_COMPARE(done.exit_code, 1);
    MNE_VERIFY(done.err.find("--agents allow") != std::string::npos);
    done = run({"--no-cache"});
    MNE_COMPARE(done.exit_code, 1);
    MNE_VERIFY(done.err.find("not serving") != std::string::npos);

    done = run({"--agents", "allow"});
    MNE_COMPARE(done.exit_code, 0);
    MNE_VERIFY(report(done)["agents"]["allowed"].to_bool());
    MNE_COMPARE(run({"--no-cache"}).exit_code, 0);
    std::filesystem::remove(m_settings.path() / "settings.json");
}

//=============================================================================================================

void TestMneMcp::listsToolsWithoutApplications()
{
    const ToolRun run = run_tool({"--list-tools", "--no-cache"});
    MNE_COMPARE(run.exit_code, 0);
    const JSONArray tools = JSONDocument::from_json(run.out).object()["tools"].to_array();
    std::vector<std::string> names;
    for (const JSONValue& tool : tools) {
        names.push_back(tool["name"].to_std_string());
    }
    MNE_COMPARE(names, (std::vector<std::string>{"mne_instances", "mne_setup", "mne_device", "mne_pipeline", "mne_acquisition", "mne_observe", "mne_command"}));
    // Without a registry the gateway describes the actions, and their parameters are not constrained yet
    const JSONObject acquisition = tool_named(tools, "mne_acquisition");
    MNE_VERIFY(acquisition["description"].to_string().find("Starts the devices") != std::string::npos);
    MNE_COMPARE(acquisition["annotations"]["readOnlyHint"].to_bool(true), false);
    MNE_COMPARE(acquisition["annotations"]["destructiveHint"].to_bool(false), true);
    MNE_COMPARE(acquisition["annotations"]["openWorldHint"].to_bool(true), false);
    MNE_COMPARE(tool_named(tools, "mne_observe")["annotations"]["readOnlyHint"].to_bool(false), true);
    MNE_COMPARE(tool_named(tools, "mne_observe")["annotations"]["idempotentHint"].to_bool(false), true);
    MNE_COMPARE(tool_named(tools, "mne_instances")["annotations"]["readOnlyHint"].to_bool(true), false);
    MNE_VERIFY(acquisition["inputSchema"]["properties"]["action"]["enum"].to_array().contains(JSONValue("record_start")));
    MNE_VERIFY(acquisition["outputSchema"]["properties"].to_object().contains("result"));

    // No application: an action says how to start one
    Gateway gateway;
    MNE_VERIFY(gateway.start({"--no-cache"}));
    const JSONObject result = gateway.call("mne_observe", JSONObject{{"action", "status"}});
    MNE_COMPARE(result["isError"].to_bool(false), true);
    MNE_COMPARE(error_code(result), std::string("no_instance"));
    MNE_VERIFY(result["content"][0]["text"].to_string().find("mne_instances") != std::string::npos);
    // mne_instances launch without an mne_scan to start
    Gateway noScan;
    MNE_VERIFY(noScan.start({"--no-cache", "--scan", (std::filesystem::path(m_dir.path()) / "missing").string()}));
    MNE_COMPARE(error_code(noScan.call("mne_instances", JSONObject{{"action", "launch"}})), std::string("not_found"));
    MNE_COMPARE(error_code(noScan.call("mne_instances", JSONObject{{"action", "launch"}, {"application", "mne_dipole_fit"}})), std::string("invalid_params"));
    MNE_COMPARE(noScan.call("mne_instances", JSONObject{{"action", "list"}})["structuredContent"]["result"]["instances"].to_array().size(), std::size_t{0});
    MNE_COMPARE(gateway.finish(), 0);
    MNE_COMPARE(noScan.finish(), 0);

    // Before MNE Scan ever ran, its registry export (mne_scan --headless --registry-json <file>) describes the tools
    if (std::filesystem::exists(executable("mne_scan"))) {
        const ToolRun exported = run_tool({"--list-tools", "--no-tools", "--no-cache"}, true);
        MNE_COMPARE(exported.exit_code, 0);
        const JSONArray described = JSONDocument::from_json(exported.out).object()["tools"].to_array();
        const std::string about = tool_named(described, "mne_acquisition")["description"].to_std_string();
        MNE_VERIFY2(about.find("[recording.start;") != std::string::npos, about.c_str());
        MNE_VERIFY(tool_named(described, "mne_app_scan").empty());
    }
    // MNE Browse on the shared frame: its browse.* commands are a tool before it runs (mne_browse --registry-json)
    if (std::filesystem::exists(executable("mne_browse"))) {
        const ToolRun exported = run_tool({"--list-tools", "--no-tools", "--no-cache"}, true);
        MNE_COMPARE(exported.exit_code, 0);
        const JSONObject browse = tool_named(JSONDocument::from_json(exported.out).object()["tools"].to_array(), "mne_app_browse");
        MNE_VERIFY2(!browse.empty(), "mne_browse is offered as mne_app_browse");
        const JSONArray commands = browse["inputSchema"]["properties"]["command"]["enum"].to_array();
        MNE_VERIFY(commands.contains(JSONValue("browse.average")) && commands.contains(JSONValue("browse.filter")));
    }
}

//=============================================================================================================

void TestMneMcp::checksProtocolVersionsAndMessages()
{
    Gateway gateway;
    MNE_VERIFY(gateway.start({"--no-cache"}));

    const JSONObject discover = gateway.request("server/discover");
    MNE_COMPARE(discover["result"]["resultType"].to_std_string(), std::string("complete"));
    MNE_COMPARE(discover["result"]["supportedVersions"][0].to_std_string(), std::string(kModern));
    MNE_VERIFY(discover["result"]["supportedVersions"].to_array().contains(JSONValue("2025-11-25")));
    MNE_COMPARE(discover["result"]["capabilities"]["tools"]["listChanged"].to_bool(false), true);
    MNE_COMPARE(discover["result"]["capabilities"]["resources"]["subscribe"].to_bool(false), true);
    MNE_COMPARE(discover["result"]["_meta"]["io.modelcontextprotocol/serverInfo"]["name"].to_std_string(), std::string("mne-mcp"));
    MNE_VERIFY(discover["result"]["ttlMs"].to_integer() > 0);
    MNE_VERIFY(!discover["result"]["instructions"].to_string().empty());

    // Without the per-request metadata and without initialize
    const JSONObject bare = gateway.request("tools/list", JSONObject(), false);
    MNE_COMPARE(bare["error"]["code"].to_integer(), std::int64_t{-32602});
    MNE_VERIFY(bare["error"]["data"]["supported"].to_array().contains(JSONValue(kModern)));
    // An unknown version
    const JSONObject old = gateway.request("tools/list", JSONObject{{"_meta", modern_meta("1900-01-01")}}, false);
    MNE_COMPARE(old["error"]["code"].to_integer(), std::int64_t{-32022});
    MNE_COMPARE(old["error"]["data"]["requested"].to_std_string(), std::string("1900-01-01"));
    MNE_COMPARE(old["error"]["data"]["supported"][0].to_std_string(), std::string(kModern));
    // The capabilities are required
    const JSONObject noCapabilities = gateway.request("tools/list", JSONObject{{"_meta", JSONObject{{"io.modelcontextprotocol/protocolVersion", kModern}}}}, false);
    MNE_COMPARE(noCapabilities["error"]["code"].to_integer(), std::int64_t{-32602});
    // ping needs nothing; removed or unknown methods are not found
    MNE_COMPARE(gateway.request("ping", JSONObject(), false)["result"]["resultType"].to_std_string(), std::string("complete"));
    MNE_COMPARE(gateway.request("prompts/list")["error"]["code"].to_integer(), std::int64_t{-32601});

    // Malformed messages
    gateway.send_line("{not json");
    MNE_VERIFY(gateway.wait_for([](const JSONObject& m) { return m["error"]["code"].to_integer() == -32700; })["id"].is_null());
    gateway.send_line(R"([{"jsonrpc":"2.0","id":90,"method":"ping"}])");
    MNE_VERIFY(gateway.wait_for([](const JSONObject& m) { return m["error"]["code"].to_integer() == -32600; })["id"].is_null());
    gateway.send_line(R"({"jsonrpc":"2.0","id":91})");
    MNE_COMPARE(gateway.response(91)["error"]["code"].to_integer(), std::int64_t{-32600});
    gateway.send_line(R"({"jsonrpc":"2.0","id":92,"method":"ping","params":[1]})");
    MNE_COMPARE(gateway.response(92)["error"]["code"].to_integer(), std::int64_t{-32602});
    gateway.send_line(R"({"jsonrpc":"1.0","id":93,"method":"ping"})");
    MNE_COMPARE(gateway.response(93)["error"]["code"].to_integer(), std::int64_t{-32600});
    gateway.send_line(R"({"jsonrpc":"2.0","id":null,"method":"ping"})");
    MNE_VERIFY(!gateway.wait_for([](const JSONObject& m) { return m["error"]["code"].to_integer() == -32600; }).empty());
    gateway.send_line(R"({"jsonrpc":"2.0","id":94,"result":{}})");                // a response is ignored
    gateway.send_line(R"({"jsonrpc":"2.0","method":"tools/list","params":[1]})"); // a malformed notification too
    gateway.send_line(R"({"jsonrpc":"2.0","method":"notifications/unknown"})");   // and an unknown one
    gateway.send_line("   ");
    // tools/call and resources/read need their names
    MNE_COMPARE(gateway.request("tools/call", JSONObject{{"arguments", JSONObject()}})["error"]["code"].to_integer(), std::int64_t{-32602});
    MNE_COMPARE(gateway.request("resources/read", JSONObject())["error"]["code"].to_integer(), std::int64_t{-32602});
    MNE_COMPARE(gateway.request("tools/call", JSONObject{{"name", "mne_nothing"}})["error"]["code"].to_integer(), std::int64_t{-32602});
    MNE_COMPARE(gateway.request("resources/read", JSONObject{{"uri", "mne://nothing"}})["error"]["code"].to_integer(), std::int64_t{-32602});
    MNE_COMPARE(gateway.request("resources/read", JSONObject{{"uri", "mne://instances/x"}})["error"]["code"].to_integer(), std::int64_t{-32602});
    MNE_COMPARE(gateway.request("resources/read", JSONObject{{"uri", "mne://instances/none-1/status"}})["error"]["code"].to_integer(), std::int64_t{-32602});
    MNE_COMPARE(gateway.request("resources/subscribe", JSONObject())["error"]["code"].to_integer(), std::int64_t{-32602});
    MNE_COMPARE(gateway.request("resources/templates/list")["result"]["resourceTemplates"].to_array().size(), std::size_t{3});
    MNE_COMPARE(gateway.finish(), 0);
}

//=============================================================================================================

void TestMneMcp::servesTheInitializeHandshake()
{
    FakeApplication application("mne_fake");
    MNE_VERIFY(application.ok());
    Gateway gateway;
    MNE_VERIFY(gateway.start({"--no-cache", "--poll", "50"}));
    const JSONObject initialized = gateway.request(
        "initialize", JSONObject{{"protocolVersion", "2025-06-18"}, {"capabilities", JSONObject()}, {"clientInfo", JSONObject{{"name", "legacy"}, {"version", "1"}}}},
        false);
    MNE_COMPARE(initialized["result"]["protocolVersion"].to_std_string(), std::string("2025-06-18"));
    MNE_COMPARE(initialized["result"]["serverInfo"]["name"].to_std_string(), std::string("mne-mcp"));
    MNE_COMPARE(initialized["result"]["capabilities"]["tools"]["listChanged"].to_bool(false), true);
    gateway.notify("notifications/initialized", JSONObject());
    // From now on requests need no metadata
    MNE_COMPARE(gateway.request("tools/list", JSONObject(), false)["result"]["tools"].to_array().size(), std::size_t{7});
    MNE_COMPARE(gateway.request("ping", JSONObject(), false)["result"]["resultType"].to_std_string(), std::string("complete"));
    const std::string status = std::format("mne://instances/{}/status", application.id());
    MNE_VERIFY(gateway.request("resources/subscribe", JSONObject{{"uri", status}}, false).contains("result"));
    // An earlier client gets the notifications without a subscription id
    application.server().publish("observe.status", JSONObject{{"state", "ready"}});
    const JSONObject updated = gateway.notification("notifications/resources/updated");
    MNE_COMPARE(updated["params"]["uri"].to_std_string(), status);
    MNE_VERIFY(!updated["params"].to_object().contains("_meta"));
    std::ignore = application.registry().add(make_entry("devices/eeg/impedance", CommandKind::Status, EffectObserve, object_schema(JSONObject()),
                                                        [](const JSONObject&) -> CommandOutcome { return JSONValue(JSONObject{{"value", 5}}); }));
    MNE_VERIFY(!gateway.notification("notifications/tools/list_changed").empty());
    MNE_VERIFY(gateway.request("resources/unsubscribe", JSONObject{{"uri", status}}, false).contains("result"));
    // An unknown version falls back to the newest earlier revision
    Gateway other;
    MNE_VERIFY(other.start({"--no-cache"}));
    MNE_COMPARE(other.request("initialize", JSONObject{{"protocolVersion", "1999-01-01"}}, false)["result"]["protocolVersion"].to_std_string(), std::string("2025-11-25"));
    MNE_COMPARE(gateway.finish(), 0);
    MNE_COMPARE(other.finish(), 0);
}

//=============================================================================================================

void TestMneMcp::generatesToolsFromTheRegistry()
{
    FakeApplication application("mne_fake");
    MNE_VERIFY(application.ok());
    Gateway gateway;
    MNE_VERIFY(gateway.start({"--no-cache"}));
    const JSONObject listed = gateway.request("tools/list");
    MNE_COMPARE(listed["result"]["resultType"].to_std_string(), std::string("complete"));
    MNE_COMPARE(listed["result"]["cacheScope"].to_std_string(), std::string("private"));
    const JSONArray tools = listed["result"]["tools"].to_array();
    // Only what the registry offers: no workspace, presets or recording commands here
    const JSONObject setup = tool_named(tools, "mne_setup");
    MNE_COMPARE(setup["inputSchema"]["properties"]["action"]["enum"].to_array(), JSONArray{"load"});
    MNE_COMPARE(setup["inputSchema"]["properties"]["file"]["type"].to_std_string(), std::string("string"));
    MNE_COMPARE(setup["inputSchema"]["additionalProperties"].to_bool(true), false);
    const JSONObject acquisition = tool_named(tools, "mne_acquisition");
    MNE_COMPARE(acquisition["inputSchema"]["properties"]["action"]["enum"].to_array(), (JSONArray{"start", "annotate"}));
    const std::string description = acquisition["description"].to_std_string();
    MNE_VERIFY2(description.find("Adds a marker to the event log and the recording.") != std::string::npos, description.c_str());
    MNE_VERIFY(description.find("Parameters: code, label*") != std::string::npos);
    MNE_VERIFY(description.find(R"(Example: {"action":"annotate","code":1,"label":"eyes closed"})") != std::string::npos);
    MNE_VERIFY(description.find("when ready|stopped") != std::string::npos);
    MNE_VERIFY(description.find("refused until the operator") != std::string::npos);
    // A property of only some actions names them
    MNE_VERIFY(acquisition["inputSchema"]["properties"]["label"]["description"].to_string().find("(action annotate)") != std::string::npos);
    MNE_COMPARE(acquisition["annotations"]["destructiveHint"].to_bool(false), true);
    MNE_COMPARE(acquisition["annotations"]["idempotentHint"].to_bool(true), false);
    const JSONObject observe = tool_named(tools, "mne_observe");
    MNE_COMPARE(observe["annotations"]["readOnlyHint"].to_bool(false), true);
    MNE_VERIFY(observe["inputSchema"]["properties"]["action"]["enum"].to_array().contains(JSONValue("wait")));
    MNE_VERIFY(!observe["inputSchema"]["properties"]["action"]["enum"].to_array().contains(JSONValue("latency")));
    MNE_COMPARE(observe["outputSchema"]["properties"]["result"]["anyOf"][0]["type"].to_std_string(), std::string("object"));
    // The live node parameters are named in the description of mne_pipeline
    const JSONObject pipeline = tool_named(tools, "mne_pipeline");
    MNE_VERIFY(pipeline["description"].to_string().find("filter/h_freq") != std::string::npos);
    MNE_COMPARE(pipeline["annotations"]["idempotentHint"].to_bool(false), true);
    // Deterministic: the same list again
    MNE_COMPARE(gateway.request("tools/list")["result"]["tools"].to_array(), tools);
    MNE_COMPARE(gateway.finish(), 0);
}

//=============================================================================================================

void TestMneMcp::observesAndIsRefusedUntilGranted()
{
    FakeApplication application("mne_fake");
    MNE_VERIFY(application.ok());
    Gateway gateway;
    MNE_VERIFY(gateway.start({"--no-cache", "--name", "assistant"}));

    const JSONObject listed = gateway.call("mne_instances", JSONObject{{"action", "list"}});
    MNE_COMPARE(listed["isError"].to_bool(true), false);
    const JSONObject first = listed["structuredContent"]["result"]["instances"][0].to_object();
    MNE_COMPARE(first["id"].to_std_string(), application.id());
    MNE_COMPARE(first["access"].to_std_string(), std::string("observe"));
    MNE_COMPARE(first["connected"].to_bool(false), true);
    MNE_COMPARE(first["setup"].to_std_string(), std::string("fake"));
    MNE_COMPARE(error_code(gateway.call("mne_instances", JSONObject{{"action", "nothing"}})), std::string("invalid_params"));

    const JSONObject status = gateway.call("mne_observe", JSONObject{{"action", "status"}});
    MNE_COMPARE(status["structuredContent"]["result"]["state"].to_std_string(), std::string("ready"));
    MNE_COMPARE(status["structuredContent"]["instance"].to_std_string(), application.id());
    MNE_COMPARE(status["structuredContent"]["command"].to_std_string(), std::string("observe.status"));
    MNE_VERIFY(status["content"][0]["text"].to_string().find(R"("state":"ready")") != std::string::npos);

    // Long lists and texts are shortened unless the full detail is asked for
    const JSONObject events = gateway.call("mne_observe", JSONObject{{"action", "events"}, {"limit", 5}});
    MNE_COMPARE(events["structuredContent"]["truncated"].to_bool(false), true);
    MNE_COMPARE(events["structuredContent"]["result"]["events"].to_array().size(), std::size_t{100});
    MNE_VERIFY(events["structuredContent"]["result"]["events"][0]["text"].to_string().size() < 4010);
    MNE_COMPARE(gateway.call("mne_observe", JSONObject{{"action", "events"}, {"detail", "summary"}})["structuredContent"]["result"]["events"].to_array().size(),
                std::size_t{10});
    const JSONObject full = gateway.call("mne_observe", JSONObject{{"action", "events"}, {"detail", "full"}});
    MNE_COMPARE(full["structuredContent"]["result"]["events"].to_array().size(), std::size_t{150});
    MNE_VERIFY(!full["structuredContent"].to_object().contains("truncated"));

    // A parameter of another action, a missing one
    const JSONObject wrong = gateway.call("mne_acquisition", JSONObject{{"action", "start"}, {"file", "x.fif"}});
    MNE_COMPARE(error_code(wrong), std::string("invalid_params"));
    MNE_VERIFY(wrong["structuredContent"]["error"]["hint"].to_string().find("no parameters") != std::string::npos);
    const JSONObject missing = gateway.call("mne_acquisition", JSONObject{{"action", "annotate"}, {"text", "x"}});
    MNE_VERIFY(missing["structuredContent"]["error"]["hint"].to_string().find("label*") != std::string::npos);

    // Acting is refused, with the way to the grant
    const JSONObject refused = gateway.call("mne_acquisition", JSONObject{{"action", "start"}});
    MNE_COMPARE(refused["isError"].to_bool(false), true);
    MNE_COMPARE(error_code(refused), std::string("forbidden"));
    const std::string text = refused["content"][0]["text"].to_std_string();
    MNE_VERIFY2(text.find("grants them to act") != std::string::npos && text.find("control.grant") != std::string::npos, text.c_str());
    MNE_VERIFY(!application.running.load());
    MNE_VERIFY(application.agent_changes().empty());
    // The application's own errors come through with their hints
    const JSONObject invalid = gateway.call("mne_observe", JSONObject{{"action", "events"}, {"limit", "many"}});
    MNE_COMPARE(error_code(invalid), std::string("invalid_params"));
    MNE_VERIFY(invalid["content"][0]["text"].to_string().find("failed (invalid_params)") != std::string::npos);

    // The operator grants; the gateway sees the access change
    application.server().grant_agents(true);
    MNE_TRY_VERIFY_WITH_TIMEOUT(gateway.call("mne_instances", JSONObject{{"action", "list"}})["structuredContent"]["result"]["instances"][0]["access"].to_string() == "act",
                                20000);
    MNE_COMPARE(gateway.call("mne_acquisition", JSONObject{{"action", "start"}})["isError"].to_bool(true), false);
    MNE_VERIFY(application.running.load());
    MNE_COMPARE(gateway.call("mne_acquisition", JSONObject{{"action", "annotate"}, {"label", "agent says"}})["structuredContent"]["result"]["text"].to_std_string(),
                std::string("agent says"));
    // Every change the agent made reached the application with its name and kind
    const std::vector<ControlChange> changes = application.agent_changes();
    MNE_COMPARE(changes.size(), std::size_t{2});
    MNE_COMPARE(changes.front().method, std::string("scan.start"));
    MNE_COMPARE(changes.front().client.name, std::string("assistant"));
    MNE_COMPARE(changes.back().params["label"].to_std_string(), std::string("agent says"));
    MNE_COMPARE(gateway.finish(), 0);
}

//=============================================================================================================

void TestMneMcp::logsToolCalls()
{
    // A folder that does not exist cannot hold the log
    MNE_COMPARE(run_tool({"--no-cache", "--log", utf8_from_path(m_dir.path() / "missing" / "calls.jsonl")}).exit_code, 2);

    FakeApplication application("mne_fake");
    MNE_VERIFY(application.ok());
    const std::filesystem::path log = m_dir.path() / "calls.jsonl";
    std::error_code error;
    std::filesystem::remove(log, error);
    Gateway gateway;
    MNE_VERIFY(gateway.start({"--no-cache", "--log", utf8_from_path(log)}));
    MNE_COMPARE(gateway.call("mne_observe", JSONObject{{"action", "status"}})["isError"].to_bool(true), false);
    MNE_COMPARE(error_code(gateway.call("mne_acquisition", JSONObject{{"action", "start"}})), std::string("forbidden"));
    MNE_COMPARE(error_code(gateway.call("mne_instances", JSONObject{{"action", "nothing"}})), std::string("invalid_params"));
    MNE_COMPARE(gateway.finish(), 0);

    // One line per call, in the order they ended: the first answered with its result, the others with their errors
    const StringList lines = split(read_text_file(log).value_or(""), '\n', true);
    MNE_COMPARE(lines.size(), std::size_t{3});
    std::vector<JSONObject> entries;
    for (const std::string& line : lines) {
        entries.push_back(JSONDocument::from_json(line).object());
    }
    MNE_COMPARE(entries[0]["tool"].to_std_string(), std::string("mne_observe"));
    MNE_COMPARE(entries[0]["arguments"]["action"].to_std_string(), std::string("status"));
    MNE_COMPARE(entries[0]["ok"].to_bool(false), true);
    MNE_COMPARE(entries[0]["result"]["state"].to_std_string(), std::string("ready"));
    MNE_COMPARE(entries[0]["instance"].to_std_string(), application.id());
    MNE_COMPARE(entries[0]["command"].to_std_string(), std::string("observe.status"));
    MNE_VERIFY(entries[0]["seconds"].to_double(-1.0) >= 0.0);
    MNE_VERIFY(!entries[0]["time"].to_string().empty());
    MNE_VERIFY(!entries[0].contains("error"));
    MNE_COMPARE(entries[1]["ok"].to_bool(true), false);
    MNE_COMPARE(entries[1]["error"]["code"].to_std_string(), std::string("forbidden"));
    MNE_VERIFY(!entries[1]["error"]["message"].to_string().empty());
    MNE_VERIFY(!entries[1].contains("result"));
    MNE_COMPARE(entries[2]["tool"].to_std_string(), std::string("mne_instances"));
    MNE_COMPARE(entries[2]["error"]["code"].to_std_string(), std::string("invalid_params"));

    // A second gateway on the same log appends
    Gateway again;
    MNE_VERIFY(again.start({"--no-cache", "--log", utf8_from_path(log)}));
    MNE_COMPARE(again.call("mne_observe", JSONObject{{"action", "status"}})["isError"].to_bool(true), false);
    MNE_COMPARE(again.finish(), 0);
    MNE_COMPARE(split(read_text_file(log).value_or(""), '\n', true).size(), std::size_t{4});
}

//=============================================================================================================

void TestMneMcp::addressesControlsParametersAndCommands()
{
    FakeApplication application("mne_fake");
    MNE_VERIFY(application.ok());
    application.server().grant_agents(true);
    Gateway gateway;
    MNE_VERIFY(gateway.start({"--no-cache"}));

    MNE_COMPARE(gateway.call("mne_device", JSONObject{{"action", "open"}, {"name", "amp"}})["isError"].to_bool(true), false);
    const JSONObject controls = gateway.call("mne_device", JSONObject{{"action", "controls"}});
    MNE_COMPARE(controls["structuredContent"]["result"]["entries"][0]["id"].to_std_string(), std::string("devices/amp/gain"));
    MNE_COMPARE(controls["structuredContent"]["result"]["entries"][0]["value"]["type"].to_std_string(), std::string("number"));
    MNE_COMPARE(gateway.call("mne_device", JSONObject{{"action", "controls"}, {"device", "other"}})["structuredContent"]["result"]["entries"].to_array().size(),
                std::size_t{0});
    const JSONObject set = gateway.call("mne_device", JSONObject{{"action", "set"}, {"device", "amp"}, {"control", "gain"}, {"value", 4.0}});
    MNE_COMPARE(set["structuredContent"]["result"]["value"].to_double(), 4.0);
    MNE_COMPARE(gateway.call("mne_device", JSONObject{{"action", "get"}, {"device", "amp"}, {"control", "gain"}})["structuredContent"]["command"].to_std_string(),
                std::string("devices/amp/gain"));
    MNE_COMPARE(application.gain.load(), 4.0);
    // A parameter takes no arguments; set needs a value; both names are needed
    MNE_COMPARE(error_code(gateway.call("mne_device", JSONObject{{"action", "invoke"}, {"device", "amp"}, {"control", "gain"}})), std::string("invalid_params"));
    MNE_COMPARE(error_code(gateway.call("mne_device", JSONObject{{"action", "set"}, {"device", "amp"}, {"control", "gain"}})), std::string("invalid_params"));
    MNE_COMPARE(error_code(gateway.call("mne_device", JSONObject{{"action", "get"}, {"device", "amp"}})), std::string("invalid_params"));
    MNE_COMPARE(error_code(gateway.call("mne_device", JSONObject{{"action", "get"}, {"control", "gain"}})), std::string("invalid_params"));

    const JSONObject parameters = gateway.call("mne_pipeline", JSONObject{{"action", "parameters"}, {"node", "filter"}});
    MNE_COMPARE(parameters["structuredContent"]["result"]["entries"].to_array().size(), std::size_t{1});
    const JSONObject changed = gateway.call("mne_pipeline", JSONObject{{"action", "set"}, {"node", "filter"}, {"parameter", "h_freq"}, {"value", 30.0}, {"at", "now"}});
    MNE_COMPARE(changed["isError"].to_bool(true), false);
    MNE_COMPARE(gateway.call("mne_pipeline", JSONObject{{"action", "get"}, {"node", "filter"}, {"parameter", "h_freq"}})["structuredContent"]["result"]["value"].to_double(), 30.0);
    MNE_COMPARE(error_code(gateway.call("mne_pipeline", JSONObject{{"action", "get"}, {"node", "filter"}, {"parameter", "l_freq"}})), std::string("unknown_command"));

    const JSONObject found = gateway.call("mne_command", JSONObject{{"action", "search"}, {"query", "Test  OBSERVE"}});
    MNE_COMPARE(found["structuredContent"]["result"]["entries"].to_array().size(), std::size_t{4});
    MNE_COMPARE(gateway.call("mne_command", JSONObject{{"action", "search"}})["structuredContent"]["result"]["entries"].to_array().size(), application.registry().size());
    const JSONObject described = gateway.call("mne_command", JSONObject{{"action", "describe"}, {"command", "marker.add"}});
    MNE_COMPARE(described["structuredContent"]["result"]["params"]["required"][0].to_std_string(), std::string("label"));
    MNE_COMPARE(error_code(gateway.call("mne_command", JSONObject{{"action", "describe"}, {"command", "nothing"}})), std::string("unknown_command"));
    MNE_COMPARE(error_code(gateway.call("mne_command", JSONObject{{"action", "describe"}})), std::string("invalid_params"));
    const JSONObject ran = gateway.call("mne_command", JSONObject{{"action", "run"}, {"command", "marker.add"}, {"params", JSONObject{{"label", "run"}}}});
    MNE_COMPARE(ran["structuredContent"]["result"]["text"].to_std_string(), std::string("run"));
    MNE_COMPARE(error_code(gateway.call("mne_command", JSONObject{{"action", "run"}, {"command", "control.grant"}})), std::string("forbidden"));
    MNE_COMPARE(error_code(gateway.call("mne_command", JSONObject{{"action", "run"}})), std::string("invalid_params"));

    // Resources: the applications and the observation of each
    MNE_COMPARE(gateway.request("resources/list")["result"]["resources"].to_array().size(), std::size_t{4});
    const JSONObject instances = gateway.request("resources/read", JSONObject{{"uri", "mne://instances"}});
    MNE_VERIFY(instances["result"]["contents"][0]["text"].to_string().find(application.id()) != std::string::npos);
    const JSONObject alerts = gateway.request("resources/read", JSONObject{{"uri", std::format("mne://instances/{}/alerts", application.id())}});
    const JSONObject alertList = JSONDocument::from_json(alerts["result"]["contents"][0]["text"].to_string()).object();
    MNE_COMPARE(alertList["alerts"].to_array().size(), std::size_t{20});
    MNE_COMPARE(alertList["alerts"][0]["sequence"].to_integer(), std::int64_t{5});
    const JSONObject results = gateway.request("resources/read", JSONObject{{"uri", std::format("mne://instances/{}/results", application.id())}});
    MNE_COMPARE(results["result"]["contents"][0]["mimeType"].to_std_string(), std::string("application/json"));
    MNE_COMPARE(gateway.finish(), 0);
}

//=============================================================================================================

void TestMneMcp::reportsRegistryChangesAndResourceUpdates()
{
    auto application = std::make_unique<FakeApplication>("mne_fake");
    MNE_VERIFY(application->ok());
    application->server().grant_agents(true);
    Gateway gateway;
    MNE_VERIFY(gateway.start({"--no-cache", "--poll", "50"}));
    MNE_VERIFY(gateway.call("mne_instances", JSONObject{{"action", "list"}})["structuredContent"]["result"]["instances"][0]["connected"].to_bool(false));

    const std::string status = std::format("mne://instances/{}/status", application->id());
    const std::string alerts = std::format("mne://instances/{}/alerts", application->id());
    const std::int64_t listen = gateway.send("subscriptions/listen", JSONObject{{"notifications", JSONObject{{"toolsListChanged", true}, {"resourcesListChanged", true}, {"resourceSubscriptions", JSONArray{status, alerts, status}}}}});
    const JSONObject acknowledged = gateway.notification("notifications/subscriptions/acknowledged");
    MNE_COMPARE(acknowledged["params"]["_meta"]["io.modelcontextprotocol/subscriptionId"].to_integer(), listen);
    MNE_COMPARE(acknowledged["params"]["notifications"]["resourceSubscriptions"].to_array().size(), std::size_t{2});
    // A second stream with nothing but tool changes
    const std::int64_t toolsOnly = gateway.send("subscriptions/listen", JSONObject{{"notifications", JSONObject{{"toolsListChanged", true}}}});
    MNE_VERIFY(!gateway.notification("notifications/subscriptions/acknowledged").empty());

    // A device opens: its controls appear in the description of mne_device, and both streams hear of it
    MNE_COMPARE(gateway.call("mne_device", JSONObject{{"action", "open"}, {"name", "amp"}})["isError"].to_bool(true), false);
    std::set<std::int64_t> streams;
    for (int i = 0; i < 2; ++i) {
        streams.insert(gateway.notification("notifications/tools/list_changed")["params"]["_meta"]["io.modelcontextprotocol/subscriptionId"].to_integer());
    }
    MNE_COMPARE(streams, (std::set<std::int64_t>{listen, toolsOnly}));
    MNE_VERIFY(tool_named(gateway.request("tools/list")["result"]["tools"].to_array(), "mne_device")["description"].to_string().find("amp/gain") != std::string::npos);

    // Pushed status and alerts update the subscribed resources
    application->server().publish("observe.status", JSONObject{{"state", "running"}});
    MNE_COMPARE(gateway.notification("notifications/resources/updated")["params"]["uri"].to_std_string(), status);
    application->server().publish("events.appended", JSONObject{{"kind", "alert"}, {"text", "flat channel"}});
    MNE_COMPARE(gateway.notification("notifications/resources/updated")["params"]["uri"].to_std_string(), alerts);

    // A cancelled stream ends; the application ends, and the list of resources changes
    gateway.notify("notifications/cancelled", JSONObject{{"requestId", toolsOnly}});
    application.reset();
    const JSONObject gone = gateway.notification("notifications/resources/list_changed");
    MNE_COMPARE(gone["params"]["_meta"]["io.modelcontextprotocol/subscriptionId"].to_integer(), listen);
    MNE_COMPARE(gateway.request("resources/list")["result"]["resources"].to_array().size(), std::size_t{1});
    // At the end of the input the open stream is closed with a result, the cancelled one is not
    MNE_COMPARE(gateway.finish(), 0);
    const JSONObject closed = gateway.wait_for([listen](const JSONObject& m) { return m["id"].to_integer(-1) == listen; }, 0ms);
    MNE_COMPARE(closed["result"]["_meta"]["io.modelcontextprotocol/subscriptionId"].to_integer(), listen);
    MNE_VERIFY(gateway.wait_for([toolsOnly](const JSONObject& m) { return m["id"].to_integer(-1) == toolsOnly; }, 0ms).empty());
}

//=============================================================================================================

void TestMneMcp::waitsAndCancels()
{
    FakeApplication application("mne_fake");
    MNE_VERIFY(application.ok());
    Gateway gateway;
    MNE_VERIFY(gateway.start({"--no-cache"}));

    const JSONObject ready = gateway.call("mne_observe", JSONObject{{"action", "wait"}, {"field", "state"}, {"equals", "ready"}});
    MNE_COMPARE(ready["structuredContent"]["result"]["met"].to_bool(false), true);
    const JSONObject notYet = gateway.call("mne_observe", JSONObject{{"action", "wait"}, {"field", "run.seconds"}, {"at_least", 10}, {"timeout", 0.3}});
    MNE_COMPARE(notYet["structuredContent"]["result"]["met"].to_bool(true), false);
    MNE_COMPARE(notYet["structuredContent"]["result"]["value"].to_double(-1.0), 0.0);
    const JSONObject nowhere = gateway.call("mne_observe", JSONObject{{"action", "wait"}, {"field", "no.such"}, {"equals", 1}, {"timeout", 0}});
    MNE_VERIFY(nowhere["structuredContent"]["result"]["value"].is_null());
    MNE_COMPARE(error_code(gateway.call("mne_observe", JSONObject{{"action", "wait"}})), std::string("invalid_params"));

    // A long wait, cancelled: no answer to it, and the gateway goes on serving
    const std::int64_t waiting = gateway.send("tools/call", JSONObject{{"name", "mne_observe"}, {"arguments", JSONObject{{"action", "wait"}, {"field", "state"}, {"equals", "never"}, {"timeout", 300}}}});
    MNE_COMPARE(gateway.request("ping")["result"]["resultType"].to_std_string(), std::string("complete"));
    gateway.notify("notifications/cancelled", JSONObject{{"requestId", waiting}, {"reason", "the user stopped it"}});
    MNE_VERIFY(gateway.response(waiting, 2s).empty());
    MNE_VERIFY(!gateway.request("tools/list").empty());
    // A wait that runs when the input ends is cancelled, too
    std::ignore = gateway.send("tools/call", JSONObject{{"name", "mne_observe"}, {"arguments", JSONObject{{"action", "wait"}, {"equals", "never"}, {"timeout", 300}}}});
    MNE_COMPARE(gateway.finish(), 0);
}

//=============================================================================================================

void TestMneMcp::choosesAmongSeveralApplications()
{
    FakeApplication one("mne_fake");
    FakeApplication two("mne_other");
    MNE_VERIFY(one.ok() && two.ok());
    Gateway gateway;
    MNE_VERIFY(gateway.start({"--no-cache"}));
    const JSONObject ambiguous = gateway.call("mne_observe", JSONObject{{"action", "status"}});
    MNE_COMPARE(error_code(ambiguous), std::string("ambiguous_instance"));
    MNE_VERIFY(ambiguous["structuredContent"]["error"]["message"].to_string().find(two.id()) != std::string::npos);
    two.running.store(true);
    MNE_COMPARE(gateway.call("mne_observe", JSONObject{{"action", "status"}, {"instance", two.id()}})["structuredContent"]["result"]["state"].to_std_string(),
                std::string("running"));
    MNE_COMPARE(error_code(gateway.call("mne_observe", JSONObject{{"action", "status"}, {"instance", "mne_none-1"}})), std::string("unknown_instance"));
    MNE_COMPARE(gateway.request("resources/list")["result"]["resources"].to_array().size(), std::size_t{7});
    // An application gone since the last look is reported as such
    two.close();
    MNE_VERIFY(!error_code(gateway.call("mne_observe", JSONObject{{"action", "status"}, {"instance", two.id()}})).empty());
    MNE_COMPARE(gateway.finish(), 0);
}

//=============================================================================================================

void TestMneMcp::remembersRegistries()
{
    {
        FakeApplication application("mne_fake");
        MNE_VERIFY(application.ok());
        Gateway gateway;
        MNE_VERIFY(gateway.start());
        MNE_COMPARE(gateway.request("tools/list")["result"]["tools"].to_array().size(), std::size_t{7});
        MNE_COMPARE(gateway.finish(), 0);
    }
    const std::filesystem::path cache = m_settings.path() / "mcp" / "mne_fake.registry.json";
    MNE_VERIFY(std::filesystem::exists(cache));
    // Without a running application the tools are described by the remembered registry, without its live entries
    const ToolRun run = run_tool({"--list-tools"});
    MNE_COMPARE(run.exit_code, 0);
    const JSONArray tools = JSONDocument::from_json(run.out).object()["tools"].to_array();
    MNE_VERIFY(tool_named(tools, "mne_acquisition")["description"].to_string().find("Adds a marker to the event log and the recording.") != std::string::npos);
    MNE_COMPARE(tool_named(tools, "mne_acquisition")["inputSchema"]["properties"]["action"]["enum"].to_array(), (JSONArray{"start", "annotate"}));
    MNE_VERIFY(tool_named(tools, "mne_pipeline")["description"].to_string().find("filter/h_freq") == std::string::npos);
    // A broken cache file is skipped
    const std::filesystem::path broken = cache.parent_path() / "mne_broken.registry.json";
    {
        std::ofstream file(broken, std::ios::binary);
        file << "{nothing";
        MNE_VERIFY(file.good());
    }
    MNE_COMPARE(run_tool({"--list-tools"}).exit_code, 0);
}

//=============================================================================================================

void TestMneMcp::agentControlsTheScanService()
{
    if (!std::filesystem::exists(executable("mne_scan"))) {
        MNE_SKIP("mne_scan is not built");
    }
    const std::filesystem::path raw = resources() / "data" / "mne-cpp-test-data" / "MEG" / "sample" / "sample_audvis_trunc_raw.fif";
    std::error_code error;
    if (!std::filesystem::is_regular_file(raw, error)) {
        MNE_SKIP("mne-cpp-test-data is missing");
    }
    const std::filesystem::path output = std::filesystem::path(m_dir.path()) / "recordings";
    Gateway gateway;
    MNE_VERIFY(gateway.start({"--poll", "100"}));
    std::ignore = gateway.send("subscriptions/listen", JSONObject{{"notifications", JSONObject{{"toolsListChanged", true}}}});
    MNE_VERIFY(!gateway.notification("notifications/subscriptions/acknowledged").empty());

    // The agent starts the acquisition service and finds it
    const JSONObject launched = gateway.call("mne_instances", JSONObject{{"action", "launch"}, {"output", output.string()}});
    MNE_VERIFY2(!launched["isError"].to_bool(true), text_of(launched).c_str());
    const std::string id = launched["structuredContent"]["result"]["instance"]["id"].to_std_string();
    MNE_VERIFY(id.starts_with("mne_scan-"));
    const std::int64_t pid = launched["structuredContent"]["result"]["instance"]["pid"].to_integer();

    // The tools now come from MNE Scan's registry
    const JSONArray tools = gateway.request("tools/list")["result"]["tools"].to_array();
    MNE_VERIFY(tool_named(tools, "mne_acquisition")["inputSchema"]["properties"]["action"]["enum"].to_array().contains(JSONValue("record_start")));
    MNE_VERIFY(tool_named(tools, "mne_setup")["description"].to_string().find("setup.load") != std::string::npos);
    // A parameter of several actions keeps what each says about it
    const std::string fileDescription = tool_named(tools, "mne_setup")["inputSchema"]["properties"]["file"]["description"].to_std_string();
    MNE_VERIFY2(fileDescription.find("load: ") != std::string::npos && fileDescription.find("save: ") != std::string::npos, fileDescription.c_str());
    MNE_COMPARE(tool_named(tools, "mne_observe")["annotations"]["readOnlyHint"].to_bool(false), true);
    MNE_VERIFY(!gateway.notification("notifications/tools/list_changed").empty());

    // Observing is allowed, acting is not
    MNE_COMPARE(gateway.call("mne_observe", JSONObject{{"action", "status"}})["structuredContent"]["result"]["state"].to_std_string(), std::string("idle"));
    const std::string setup = (resources() / "mne_scan" / "setups" / "mna_scan_auditory.mna").string();
    const std::string uri = "fiff://" + std::filesystem::absolute(raw).lexically_normal().generic_string() + "?realtime=1&loop=1";
    const JSONObject load{{"action", "load"}, {"file", setup}, {"uri", uri}};
    MNE_COMPARE(error_code(gateway.call("mne_setup", load)), std::string("forbidden"));

    // The operator, e.g. the MNE Scan window, grants agents to act in this session
    const std::vector<ApplicationInstance> services = find_instances("mne_scan");
    const auto service = std::ranges::find(services, pid, &ApplicationInstance::pid);
    MNE_VERIFY(service != services.end());
    auto window = ControlClient::connect(*service, "window", ControlClientKind::Operator);
    MNE_VERIFY2(window, window ? "" : window.error().message.c_str());
    MNE_VERIFY((*window)->call("control.grant"));

    const JSONObject loaded = gateway.call("mne_setup", load);
    MNE_VERIFY2(!loaded["isError"].to_bool(true), text_of(loaded).c_str());
    MNE_VERIFY(!gateway.call("mne_acquisition", JSONObject{{"action", "start"}})["isError"].to_bool(true));
    const JSONObject recording = gateway.call("mne_acquisition", JSONObject{{"action", "record_start"}, {"file", "agent_raw.fif"}});
    MNE_VERIFY2(!recording["isError"].to_bool(true), text_of(recording).c_str());
    const JSONObject recorded = gateway.call("mne_observe", JSONObject{{"action", "wait"}, {"field", "recording.samples"}, {"at_least", 600}, {"timeout", 120}});
    MNE_VERIFY2(recorded["structuredContent"]["result"]["met"].to_bool(false), text_of(recorded).c_str());
    const JSONObject changed = gateway.call("mne_pipeline", JSONObject{{"action", "set"}, {"node", "filter"}, {"parameter", "h_freq"}, {"value", 30.0}});
    MNE_VERIFY2(!changed["isError"].to_bool(true), text_of(changed).c_str());
    MNE_VERIFY(!gateway.call("mne_acquisition", JSONObject{{"action", "annotate"}, {"label", "agent marker"}})["isError"].to_bool(true));
    MNE_COMPARE(gateway.call("mne_pipeline", JSONObject{{"action", "get"}, {"node", "filter"}, {"parameter", "h_freq"}})["structuredContent"]["result"]["value"].to_double(), 30.0);
    // Results come as summaries, never as data
    MNE_VERIFY(gateway.call("mne_observe", JSONObject{{"action", "results"}})["structuredContent"]["result"].to_object().contains("average"));
    const JSONObject evoked = gateway.call("mne_observe", JSONObject{{"action", "result"}, {"node", "average"}, {"name", "evoked"}});
    MNE_COMPARE(evoked["structuredContent"]["command"].to_std_string(), std::string("observe.result"));
    MNE_VERIFY(!evoked["structuredContent"]["result"].to_object().contains("data"));
    const JSONObject stopped = gateway.call("mne_acquisition", JSONObject{{"action", "record_stop"}});
    MNE_VERIFY2(!stopped["isError"].to_bool(true), text_of(stopped).c_str());
    const std::string recordedFile = stopped["structuredContent"]["result"]["file"].to_std_string();
    MNE_VERIFY(!gateway.call("mne_acquisition", JSONObject{{"action", "stop"}})["isError"].to_bool(true));

    // Every change the agent made is annotated in the recording, with the agent's name
    FIFFStream stream(path_from_utf8(recordedFile).u16string());
    MNE_VERIFY(stream.open());
    Annotations annotations;
    fiff_int_t origin[2] = {0, 0};
    MNE_VERIFY(stream.read_annotations(stream.dirtree(), annotations, origin));
    MNE_VERIFY(annotated(annotations, "agent 'mne mcp': recording.start"));
    MNE_VERIFY(annotated(annotations, "agent 'mne mcp': pipeline/filter/h_freq"));
    MNE_COMPARE(std::ranges::count(annotations, "agent marker [agent 'mne mcp': marker.add]", &Annotation::description), 1);
    MNE_COMPARE(std::ranges::count_if(annotations, [](const Annotation& note) { return note.description.find("agent marker") != std::string::npos; }), 1);

    // The operator ends the service; the gateway notices
    MNE_VERIFY((*window)->call("scan.quit"));
    MNE_TRY_VERIFY_WITH_TIMEOUT(!process_running(pid), 30000);
    MNE_TRY_VERIFY_WITH_TIMEOUT(gateway.call("mne_instances", JSONObject{{"action", "list"}})["structuredContent"]["result"]["instances"].to_array().empty(), 20000);
    MNE_COMPARE(gateway.finish(), 0);
}

//=============================================================================================================

void TestMneMcp::describesItselfAndOffersTheTools()
{
    // The gateway describes itself like every tool
    const ToolRun described = run_tool({"--describe-json"});
    MNE_COMPARE(described.exit_code, 0);
    const JSONObject self = JSONDocument::from_json(described.out).object();
    MNE_COMPARE(self["schema"].to_std_string(), std::string("mne-cpp.tool-description/1"));
    MNE_COMPARE(self["name"].to_std_string(), std::string("mne_mcp"));
    MNE_COMPARE(self["input_schema"]["properties"]["write-root"]["type"].to_std_string(), std::string("array"));

    const std::filesystem::path sample = resources() / "data" / "mne-cpp-test-data" / "MEG" / "sample";
    const std::filesystem::path raw = sample / "sample_audvis_trunc_raw.fif";
    const std::filesystem::path evoked = sample / "sample_audvis-ave.fif";
    std::error_code error;
    if (!std::filesystem::is_regular_file(raw, error) || !std::filesystem::is_regular_file(evoked, error)) {
        MNE_SKIP("mne-cpp-test-data is missing");
    }
    // The tools next to the gateway, as its manifest lists them, read within the read root
    Gateway gateway;
    MNE_VERIFY(gateway.start({"--no-apps", "--read-root", sample.string()}, true));
    const JSONArray tools = gateway.request("tools/list")["result"]["tools"].to_array();
    const JSONObject listProj = tool_named(tools, "mne_tool_list_proj");
    MNE_VERIFY2(!listProj.empty(), "mne_list_proj is offered as mne_tool_list_proj");
    MNE_COMPARE(listProj["inputSchema"]["properties"]["meas"]["x-path"].to_std_string(), std::string("input"));
    MNE_VERIFY(listProj["inputSchema"]["required"].to_array().contains(JSONValue("meas")));
    MNE_VERIFY(!listProj["inputSchema"]["properties"].to_object().contains("json"));
    MNE_COMPARE(listProj["annotations"]["readOnlyHint"].to_bool(false), true);
    MNE_COMPARE(listProj["annotations"]["destructiveHint"].to_bool(true), false);
    MNE_VERIFY(listProj["outputSchema"]["properties"]["result"]["properties"].to_object().contains("projectors"));
    MNE_VERIFY(!tool_named(tools, "mne_tool_evoked_data_summary").empty());
    MNE_VERIFY(!tool_named(tools, "mne_tool_show_fiff").empty());
    // Tools that write may destroy; acquisition, servers and the gateway itself are not offered
    if (const JSONObject sensors = tool_named(tools, "mne_tool_sensor_locations"); !sensors.empty()) {
        MNE_COMPARE(sensors["annotations"]["destructiveHint"].to_bool(false), true);
    }
    MNE_VERIFY(tool_named(tools, "mne_tool_acq").empty());
    MNE_VERIFY(tool_named(tools, "mne_tool_rt_server").empty());
    MNE_VERIFY(tool_named(tools, "mne_tool_mcp").empty());

    // mne_list_proj: the projectors as MNE-Python reads them (mne.io.read_info: three PCA vectors over the 102
    // magnetometers and the average EEG reference over the 60 EEG channels)
    const JSONObject projectors = gateway.call("mne_tool_list_proj", JSONObject{{"meas", raw.string()}});
    MNE_VERIFY2(!projectors["isError"].to_bool(true), text_of(projectors).c_str());
    const JSONObject listed = projectors["structuredContent"]["result"].to_object();
    MNE_COMPARE(listed["channels"].to_integer(), std::int64_t{376});
    MNE_COMPARE(listed["projectors"].to_array().size(), std::size_t{4});
    MNE_COMPARE(listed["projectors"][0]["description"].to_std_string(), std::string("PCA-v1"));
    MNE_COMPARE(listed["projectors"][0]["vectors"].to_integer(), std::int64_t{1});
    MNE_COMPARE(listed["projectors"][0]["channels"].to_integer(), std::int64_t{102});
    MNE_COMPARE(listed["projectors"][3]["kind"].to_integer(), std::int64_t{10});
    MNE_COMPARE(listed["projectors"][3]["channels"].to_integer(), std::int64_t{60});
    MNE_COMPARE(projectors["structuredContent"]["exit_code"].to_integer(), std::int64_t{0});

    // mne_evoked_data_summary: the sets as mne.read_evokeds() reads them
    const JSONObject summary = gateway.call("mne_tool_evoked_data_summary", JSONObject{{"meas", evoked.string()}});
    MNE_VERIFY2(!summary["isError"].to_bool(true), text_of(summary).c_str());
    const JSONArray sets = summary["structuredContent"]["result"]["sets"].to_array();
    MNE_COMPARE(sets.size(), std::size_t{4});
    const std::vector<std::int64_t> naves{55, 61, 67, 58};
    for (std::size_t i = 0; i < sets.size(); ++i) {
        MNE_COMPARE(sets[i]["nave"].to_integer(), naves[i]);
        MNE_COMPARE(sets[i]["samples"].to_integer(), std::int64_t{421});
        MNE_VERIFY(std::abs(sets[i]["sfreq"].to_double() - 600.614990234375) < 1e-3);
        MNE_VERIFY(std::abs(sets[i]["tmin"].to_double() + 0.1998) < 1e-3);
        MNE_COMPARE(sets[i]["channel_types"]["MEG_GRAD"].to_integer(), std::int64_t{204});
        MNE_COMPARE(sets[i]["channel_types"]["MEG_MAG"].to_integer(), std::int64_t{102});
        MNE_COMPARE(sets[i]["channel_types"]["EEG"].to_integer(), std::int64_t{60});
        MNE_COMPARE(sets[i]["channel_types"]["STIM"].to_integer(), std::int64_t{9});
        MNE_COMPARE(sets[i]["channel_types"]["EOG"].to_integer(), std::int64_t{1});
    }
    MNE_COMPARE(sets[0]["comment"].to_std_string(), std::string("Left Auditory"));

    // mne_show_fiff: the block tree of the file
    const JSONObject contents = gateway.call("mne_tool_show_fiff", JSONObject{{"in", evoked.string()}, {"blocks", true}});
    MNE_VERIFY2(!contents["isError"].to_bool(true), text_of(contents).c_str());
    MNE_VERIFY(contents["structuredContent"]["result"]["entries"].to_integer() > 0);
    MNE_VERIFY(!contents["structuredContent"]["result"]["blocks"].to_array().empty());

    // Arguments are checked against the tool's input schema before it runs
    MNE_COMPARE(gateway.call("mne_tool_list_proj", JSONObject{{"meas", 5}})["structuredContent"]["error"]["code"].to_std_string(), std::string("invalid_params"));
    MNE_COMPARE(gateway.call("mne_tool_list_proj", JSONObject{{"nothing", 1}})["structuredContent"]["error"]["code"].to_std_string(), std::string("invalid_params"));
    // A file the tool cannot read is the tool's structured error
    const JSONObject missing = gateway.call("mne_tool_list_proj", JSONObject{{"meas", (sample / "missing_raw.fif").string()}});
    MNE_COMPARE(missing["isError"].to_bool(false), true);
    MNE_VERIFY(!missing["structuredContent"]["error"]["code"].to_string().empty());
    MNE_COMPARE(gateway.finish(), 0);
}

//=============================================================================================================

void TestMneMcp::refusesToolsWithoutConsent()
{
    if (!std::filesystem::exists(fake_tool())) {
        MNE_SKIP("mne_mcp_fake_tool is not built");
    }
    mne::TemporaryDirectory writable;
    mne::TemporaryDirectory elsewhere;
    MNE_VERIFY(writable.is_valid() && elsewhere.is_valid());
    const std::filesystem::path outside = elsewhere.path() / "data.bin";
    {
        std::ofstream file(outside, std::ios::binary);
        file << "1234";
    }
    const std::string tool = fake_tool().string();

    // Without a write root no tool that writes runs
    Gateway readOnly;
    MNE_VERIFY(readOnly.start({"--no-apps", "--no-tools", "--tool", tool, "--read-root", mne::utf8_from_path(m_dir.path())}, true));
    const JSONObject fake = tool_named(readOnly.request("tools/list")["result"]["tools"].to_array(), "mne_tool_mcp_fake_tool");
    MNE_VERIFY(!fake.empty());
    MNE_COMPARE(fake["annotations"]["destructiveHint"].to_bool(false), true);
    MNE_COMPARE(fake["inputSchema"]["properties"]["out"]["x-path"].to_std_string(), std::string("output"));
    MNE_COMPARE(fake["inputSchema"]["properties"]["label"]["x-positional"].to_integer(-1), std::int64_t{0});
    MNE_VERIFY(fake["description"].to_string().find("--write-root") != std::string::npos);
    const JSONObject refused = readOnly.call("mne_tool_mcp_fake_tool", JSONObject{{"steps", 1}});
    MNE_COMPARE(refused["isError"].to_bool(false), true);
    MNE_COMPARE(refused["structuredContent"]["error"]["code"].to_std_string(), std::string("forbidden"));
    MNE_VERIFY(refused["content"][0]["text"].to_string().find("--write-root") != std::string::npos);
    // Only the user accepts a licence (D53)
    const JSONObject licence = readOnly.call("mne_tool_mcp_fake_tool", JSONObject{{"accept-license", "tribe-v2"}});
    MNE_COMPARE(licence["structuredContent"]["error"]["code"].to_std_string(), std::string("forbidden"));
    MNE_VERIFY(licence["structuredContent"]["error"]["message"].to_string().find("licence") != std::string::npos);
    MNE_COMPARE(readOnly.finish(), 0);

    // With a write root: outputs within it, inputs within the read roots
    Gateway granted;
    MNE_VERIFY(granted.start({"--no-apps", "--no-tools", "--tool", tool, "--read-root", mne::utf8_from_path(m_dir.path()), "--write-root", mne::utf8_from_path(writable.path())}, true));
    const std::filesystem::path written = writable.path() / "steps.txt";
    const JSONObject ran = granted.call("mne_tool_mcp_fake_tool", JSONObject{{"steps", 2}, {"delay", 0}, {"out", written.string()}, {"label", "-dashed"}});
    MNE_VERIFY2(!ran["isError"].to_bool(true), text_of(ran).c_str());
    MNE_COMPARE(ran["structuredContent"]["result"]["steps"].to_integer(), std::int64_t{2});
    MNE_COMPARE(ran["structuredContent"]["result"]["label"].to_std_string(), std::string("-dashed"));
    // A repeated option takes an array
    MNE_COMPARE(granted.call("mne_tool_mcp_fake_tool", JSONObject{{"delay", 0}, {"weight", JSONArray{0.25, 1, 2.5}}})["structuredContent"]["result"]["weights"].to_double(), 3.75);
    std::ifstream content(written);
    std::string line;
    std::getline(content, line);
    MNE_COMPARE(line, std::string("steps 2"));
    // A relative output lands in the write root, where the tool runs
    MNE_VERIFY(!granted.call("mne_tool_mcp_fake_tool", JSONObject{{"delay", 0}, {"out", "relative.txt"}})["isError"].to_bool(true));
    MNE_VERIFY(std::filesystem::exists(writable.path() / "relative.txt"));
    const std::filesystem::path notWritable = m_dir.path() / "not_here.txt";
    const JSONObject outsideWrite = granted.call("mne_tool_mcp_fake_tool", JSONObject{{"delay", 0}, {"out", notWritable.string()}});
    MNE_COMPARE(outsideWrite["structuredContent"]["error"]["code"].to_std_string(), std::string("forbidden"));
    MNE_VERIFY(!std::filesystem::exists(notWritable));
    const JSONObject outsideRead = granted.call("mne_tool_mcp_fake_tool", JSONObject{{"delay", 0}, {"in", outside.string()}});
    MNE_COMPARE(outsideRead["structuredContent"]["error"]["code"].to_std_string(), std::string("forbidden"));
    MNE_COMPARE(granted.call("mne_tool_mcp_fake_tool", JSONObject{{"steps", 0}})["structuredContent"]["error"]["code"].to_std_string(), std::string("invalid_params"));
    MNE_COMPARE(granted.call("mne_tool_mcp_fake_tool", JSONObject{{"mode", "sometimes"}})["structuredContent"]["error"]["code"].to_std_string(), std::string("invalid_params"));
    // A tool that fails reports its structured error and exit code
    const JSONObject failed = granted.call("mne_tool_mcp_fake_tool", JSONObject{{"mode", "fail"}});
    MNE_COMPARE(failed["isError"].to_bool(false), true);
    MNE_COMPARE(failed["structuredContent"]["exit_code"].to_integer(), std::int64_t{2});
    MNE_COMPARE(failed["structuredContent"]["error"]["code"].to_std_string(), std::string("io"));
    MNE_VERIFY(failed["content"][0]["text"].to_string().find("--mode succeed") != std::string::npos);
    MNE_COMPARE(granted.finish(), 0);
}

//=============================================================================================================

void TestMneMcp::reportsProgressAndServesTasks()
{
    if (!std::filesystem::exists(fake_tool())) {
        MNE_SKIP("mne_mcp_fake_tool is not built");
    }
    mne::TemporaryDirectory writable;
    MNE_VERIFY(writable.is_valid());
    Gateway gateway;
    MNE_VERIFY(gateway.start({"--no-apps", "--no-tools", "--tool", fake_tool().string(), "--write-root", mne::utf8_from_path(writable.path())}, true));
    MNE_VERIFY(gateway.request("server/discover")["result"]["capabilities"]["extensions"].to_object().contains("io.modelcontextprotocol/tasks"));

    // A client without the Tasks extension waits for the result and hears the progress of its token
    const std::int64_t waited =
        gateway.send("tools/call", JSONObject{{"name", "mne_tool_mcp_fake_tool"}, {"arguments", JSONObject{{"steps", 3}, {"delay", 50}}}, {"_meta", JSONObject{{"progressToken", "p1"}}}});
    const JSONObject answer = gateway.response(waited);
    MNE_COMPARE(answer["result"]["resultType"].to_std_string(), std::string("complete"));
    MNE_COMPARE(answer["result"]["structuredContent"]["result"]["steps"].to_integer(), std::int64_t{3});
    std::vector<double> progress;
    for (JSONObject note = gateway.notification("notifications/progress", 1s); !note.empty(); note = gateway.notification("notifications/progress", 1s)) {
        MNE_COMPARE(note["params"]["progressToken"].to_std_string(), std::string("p1"));
        progress.push_back(note["params"]["progress"].to_double());
    }
    MNE_VERIFY2(progress.size() >= 3, std::format("{} progress notifications", progress.size()).c_str());
    MNE_VERIFY(std::ranges::is_sorted(progress));
    MNE_COMPARE(progress.back(), 1.0);

    // A client with the Tasks extension gets a task at once and polls it
    JSONObject tasksMeta = modern_meta();
    tasksMeta.insert("io.modelcontextprotocol/clientCapabilities", JSONObject{{"extensions", JSONObject{{"io.modelcontextprotocol/tasks", JSONObject()}}}});
    const JSONObject created =
        gateway.request("tools/call", JSONObject{{"name", "mne_tool_mcp_fake_tool"}, {"arguments", JSONObject{{"steps", 5}, {"delay", 100}}}, {"_meta", tasksMeta}})["result"].to_object();
    MNE_COMPARE(created["resultType"].to_std_string(), std::string("task"));
    MNE_COMPARE(created["status"].to_std_string(), std::string("working"));
    MNE_VERIFY(created["pollIntervalMs"].to_integer() > 0);
    MNE_VERIFY(!created["createdAt"].to_string().empty());
    const std::string taskId = created["taskId"].to_std_string();
    JSONObject state;
    MNE_VERIFY(eventually(
        [&] {
            state = gateway.request("tasks/get", JSONObject{{"taskId", taskId}})["result"].to_object();
            return state["status"].to_string() != "working";
        },
        30s));
    MNE_COMPARE(state["status"].to_std_string(), std::string("completed"));
    MNE_COMPARE(state["resultType"].to_std_string(), std::string("complete"));
    MNE_COMPARE(state["result"]["structuredContent"]["result"]["steps"].to_integer(), std::int64_t{5});
    MNE_VERIFY(state["statusMessage"].to_string().find("finished") != std::string::npos);
    MNE_VERIFY(gateway.request("tasks/update", JSONObject{{"taskId", taskId}, {"inputResponses", JSONObject()}}).contains("result"));

    // A long task is cancelled
    const std::string longTask = gateway.request("tools/call", JSONObject{{"name", "mne_tool_mcp_fake_tool"}, {"arguments", JSONObject{{"steps", 1000}, {"delay", 100}}}, {"_meta", tasksMeta}})["result"]["taskId"].to_std_string();
    MNE_VERIFY(eventually([&] { return gateway.request("tasks/get", JSONObject{{"taskId", longTask}})["result"]["statusMessage"].to_string().find("step") != std::string::npos; }, 10s));
    MNE_VERIFY(gateway.request("tasks/cancel", JSONObject{{"taskId", longTask}}).contains("result"));
    MNE_COMPARE(gateway.request("tasks/get", JSONObject{{"taskId", longTask}})["result"]["status"].to_std_string(), std::string("cancelled"));
    MNE_COMPARE(gateway.request("tasks/get", JSONObject{{"taskId", "task-none"}})["error"]["code"].to_integer(), std::int64_t{-32602});
    // Tools that answer at once stay ordinary calls
    MNE_COMPARE(gateway.request("tools/call", JSONObject{{"name", "mne_instances"}, {"arguments", JSONObject{{"action", "list"}}}, {"_meta", tasksMeta}})["result"]["resultType"].to_std_string(),
                std::string("complete"));
    MNE_COMPARE(gateway.finish(), 0);
}

//=============================================================================================================

void TestMneMcp::startsApplicationsOnDemand()
{
    if (viz_application().empty()) {
        MNE_SKIP("ex_viz_application is not built");
    }
    Gateway gateway;
    MNE_VERIFY(gateway.start({"--no-tools", "--apps-dir", viz_application().parent_path().string(), "--idle", "3", "--poll", "100"}, true));

    // Its commands are tools before it runs, from its --registry-json
    const JSONObject tool = tool_named(gateway.request("tools/list")["result"]["tools"].to_array(), "mne_app_ex_viz_application");
    MNE_VERIFY2(!tool.empty(), "ex_viz_application is offered as mne_app_ex_viz_application");
    const JSONArray commands = tool["inputSchema"]["properties"]["command"]["enum"].to_array();
    MNE_VERIFY(commands.contains(JSONValue("example.frequency")));
    MNE_VERIFY(commands.contains(JSONValue("edit.undo")));
    MNE_VERIFY(!commands.contains(JSONValue("control.grant")));
    MNE_VERIFY(tool["description"].to_string().find("Sets the frequency of the sine") != std::string::npos);
    MNE_COMPARE(tool["annotations"]["readOnlyHint"].to_bool(true), false);
    MNE_COMPARE(gateway.call("mne_instances", JSONObject{{"action", "list"}})["structuredContent"]["result"]["instances"].to_array().size(), std::size_t{0});
    MNE_COMPARE(error_code(gateway.call("mne_app_ex_viz_application", JSONObject{{"command", "example.nothing"}})), std::string("unknown_command"));

    // The first call starts it headless; it may act there
    const JSONObject set = gateway.call("mne_app_ex_viz_application", JSONObject{{"command", "example.frequency"}, {"params", JSONObject{{"hz", 4.0}}}});
    MNE_VERIFY2(!set["isError"].to_bool(true), text_of(set).c_str());
    MNE_COMPARE(set["structuredContent"]["launched"].to_bool(false), true);
    const std::string id = set["structuredContent"]["instance"].to_std_string();
    MNE_VERIFY(id.starts_with("ex_viz_application-"));
    // 4 Hz over one second: 8 half periods, 2 f - 1 = 7 sign changes
    JSONObject signal = gateway.call("mne_app_ex_viz_application", JSONObject{{"command", "example.signal"}});
    MNE_COMPARE(signal["structuredContent"]["instance"].to_std_string(), id);
    MNE_VERIFY(!signal["structuredContent"].to_object().contains("launched"));
    MNE_COMPARE(signal["structuredContent"]["result"]["frequency"].to_double(), 4.0);
    MNE_COMPARE(signal["structuredContent"]["result"]["zero_crossings"].to_integer(), std::int64_t{7});
    // Undo through the registry: back to 10 Hz, 19 sign changes
    MNE_VERIFY(!gateway.call("mne_app_ex_viz_application", JSONObject{{"command", "edit.undo"}})["isError"].to_bool(true));
    signal = gateway.call("mne_app_ex_viz_application", JSONObject{{"command", "example.signal"}});
    MNE_COMPARE(signal["structuredContent"]["result"]["frequency"].to_double(), 10.0);
    MNE_COMPARE(signal["structuredContent"]["result"]["zero_crossings"].to_integer(), std::int64_t{19});
    // The application checks the parameters
    MNE_COMPARE(error_code(gateway.call("mne_app_ex_viz_application", JSONObject{{"command", "example.frequency"}, {"params", JSONObject{{"hz", 100.0}}}})),
                std::string("invalid_params"));

    const JSONObject running = gateway.call("mne_instances", JSONObject{{"action", "list"}})["structuredContent"]["result"]["instances"][0].to_object();
    MNE_COMPARE(running["id"].to_std_string(), id);
    MNE_COMPARE(running["started_by_gateway"].to_bool(false), true);
    MNE_COMPARE(running["access"].to_std_string(), std::string("act"));
    const std::int64_t pid = running["pid"].to_integer();
    MNE_VERIFY(process_running(pid));

    // Idle for longer than --idle: the gateway stops what it started
    MNE_VERIFY2(eventually([pid] { return !process_running(pid); }, 30s), "the idle instance was stopped");
    MNE_VERIFY(eventually([&] { return gateway.call("mne_instances", JSONObject{{"action", "list"}})["structuredContent"]["result"]["instances"].to_array().empty(); }, 10s));

    // mne_instances launches it too, once: a second launch finds the running instance
    const JSONObject launched = gateway.call("mne_instances", JSONObject{{"action", "launch"}, {"application", "ex_viz_application"}});
    MNE_VERIFY2(!launched["isError"].to_bool(true), text_of(launched).c_str());
    const std::string again = gateway.call("mne_instances", JSONObject{{"action", "launch"}, {"application", "ex_viz_application"}})["structuredContent"]["result"]["instance"]["id"].to_std_string();
    MNE_COMPARE(again, launched["structuredContent"]["result"]["instance"]["id"].to_std_string());
    MNE_COMPARE(error_code(gateway.call("mne_instances", JSONObject{{"action", "launch"}, {"application", "mne_dipole_fit"}})), std::string("invalid_params"));
    const std::int64_t relaunched = launched["structuredContent"]["result"]["instance"]["pid"].to_integer();
    MNE_COMPARE(gateway.finish(), 0);
    MNE_VERIFY2(eventually([relaunched] { return !process_running(relaunched); }, 20s), "the gateway stopped what it launched when it ended");
}

//=============================================================================================================

void TestMneMcp::leavesTheUsersInstanceAlone()
{
    if (viz_application().empty()) {
        MNE_SKIP("ex_viz_application is not built");
    }
    const std::string apps = viz_application().parent_path().string();
    // The user's own instance, without granting agents to act
    mne::test::ChildProcess user(viz_application(), {"--headless", "--control"});
    MNE_VERIFY(user.wait_for_started(std::chrono::milliseconds(10000)));
    const std::int64_t userPid = user.process_id();
    MNE_VERIFY(eventually([&] { return std::ranges::any_of(find_instances("ex_viz_application"), [&](const ApplicationInstance& found) { return found.pid == userPid; }); }, 60s));
    {
        Gateway gateway;
        MNE_VERIFY(gateway.start({"--no-tools", "--apps-dir", apps, "--idle", "1", "--poll", "100"}, true));
        // The gateway uses it as it is: observing works, acting needs the user's consent
        const JSONObject signal = gateway.call("mne_app_ex_viz_application", JSONObject{{"command", "example.signal"}});
        MNE_VERIFY2(!signal["isError"].to_bool(true), text_of(signal).c_str());
        MNE_COMPARE(signal["structuredContent"]["instance"].to_std_string(), std::format("ex_viz_application-{}", userPid));
        MNE_VERIFY(!signal["structuredContent"].to_object().contains("launched"));
        const JSONObject refused = gateway.call("mne_app_ex_viz_application", JSONObject{{"command", "example.frequency"}, {"params", JSONObject{{"hz", 4.0}}}});
        MNE_COMPARE(error_code(refused), std::string("forbidden"));
        MNE_VERIFY(refused["content"][0]["text"].to_string().find("grants them to act") != std::string::npos);
        MNE_COMPARE(gateway.call("mne_instances", JSONObject{{"action", "list"}})["structuredContent"]["result"]["instances"][0]["started_by_gateway"].to_bool(true), false);
        // Named instances, the channel's own methods and malformed parameters
        const std::string userId = std::format("ex_viz_application-{}", userPid);
        MNE_VERIFY(!gateway.call("mne_app_ex_viz_application", JSONObject{{"command", "app.about"}, {"instance", userId}})["isError"].to_bool(true));
        MNE_COMPARE(error_code(gateway.call("mne_app_ex_viz_application", JSONObject{{"command", "app.about"}, {"instance", "ex_viz_application-1"}})), std::string("unknown_instance"));
        MNE_COMPARE(error_code(gateway.call("mne_app_ex_viz_application", JSONObject{{"command", "control.grant"}})), std::string("forbidden"));
        MNE_COMPARE(error_code(gateway.call("mne_app_ex_viz_application", JSONObject{{"command", "example.signal"}, {"params", "none"}})), std::string("invalid_params"));
        MNE_COMPARE(error_code(gateway.call("mne_app_ex_viz_application", JSONObject{{"params", JSONObject()}})), std::string("invalid_params"));
        // Idle longer than --idle, and the gateway ends: the user's instance runs on
        std::this_thread::sleep_for(std::chrono::milliseconds(3000));
        MNE_COMPARE(user.running(), true);
        MNE_COMPARE(gateway.finish(), 0);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    MNE_COMPARE(user.running(), true);
    // Asked to end (SIGTERM; on Windows, where a headless instance has no window to close, ended at once)
    static_cast<void>(mne::terminate_process(userPid));
    MNE_VERIFY(user.wait_for_finished(std::chrono::milliseconds(20000)));

    // What the gateway started ends with it
    Gateway gateway;
    MNE_VERIFY(gateway.start({"--no-tools", "--apps-dir", apps}, true));
    const JSONObject started = gateway.call("mne_app_ex_viz_application", JSONObject{{"command", "example.signal"}});
    MNE_VERIFY2(!started["isError"].to_bool(true), text_of(started).c_str());
    MNE_COMPARE(started["structuredContent"]["launched"].to_bool(false), true);
    const std::int64_t pid = gateway.call("mne_instances", JSONObject{{"action", "list"}})["structuredContent"]["result"]["instances"][0]["pid"].to_integer();
    MNE_VERIFY(process_running(pid));
    MNE_COMPARE(gateway.finish(), 0);
    MNE_VERIFY2(eventually([pid] { return !process_running(pid); }, 20s), "the instance the gateway started ended with it");
}

//=============================================================================================================

void TestMneMcp::reportsBrokenToolsAndApplications()
{
#if defined(_WIN32)
    MNE_SKIP("the broken tools and applications are shell scripts");
#else
    // Executables that do not describe themselves are not offered; the gateway says why on standard error
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const std::filesystem::path folder = dir.path();
    const auto script = [&](const std::string& name, const std::string& body) {
        const std::filesystem::path file = folder / name;
        {
            std::ofstream out(file, std::ios::binary);
            out << "#!/bin/sh\n"
                << body << "\n";
        }
        std::filesystem::permissions(file, std::filesystem::perms::owner_all, std::filesystem::perm_options::add);
        return file;
    };
    script("mne_fails", "exit 3");
    script("mne_prints_text", "echo hello");
    script("mne_other_schema", R"(echo '{"schema": "other/1", "name": "mne_other_schema"}')");
    script("mne_wrong_name", R"(echo '{"schema": "mne-cpp.tool-description/1", "name": "mne_someone", "input_schema": {"type": "object", "properties": {}}}')");
    script("mne_no_schema", R"(echo '{"schema": "mne-cpp.tool-description/1", "name": "mne_no_schema", "input_schema": {"type": "string"}}')");
    std::ofstream(folder / "mne_not_executable") << "#!/bin/sh\n";
    std::ofstream(folder / "readme.txt") << "not a tool\n";
    // An application whose registry export fails and one that ends before it opens its channel
    script("mne_app_broken", R"(if [ "$1" = "--registry-json" ]; then exit 4; fi)");
    script("mne_app_short", R"(if [ "$1" = "--registry-json" ]; then echo '{"commands": [{"id": "short.run", "label": "Run", "effects": ["observe"]}]}'; fi; exit 0)");
    const std::filesystem::path manifest = folder / "manifest.json";
    std::ofstream(manifest) << R"({"applications": [
        {"application": "mne_app_broken", "registry": ["--registry-json"], "launch": ["--headless"]},
        {"application": "mne_app_short", "title": "Short", "registry": ["--registry-json"], "launch": ["--headless"]},
        {"application": "mne_app_missing", "registry": ["--registry-json"]},
        {"title": "no name"}]})";

    const ToolRun run = run_tool({"--list-tools", "--tools-dir", mne::utf8_from_path(dir.path()), "--manifest", manifest.string(), "--apps-dir", mne::utf8_from_path(dir.path())}, true);
    MNE_COMPARE(run.exit_code, 0);
    for (const char* reason : {"mne_fails: --describe-json failed (exit code 3)", "mne_prints_text: --describe-json wrote no JSON object",
                               "mne_other_schema: its --describe-json is not mne-cpp.tool-description/1", "mne_wrong_name: it describes itself as 'mne_someone'",
                               "mne_no_schema: its input schema is no object schema", "mne_app_broken is not described: its registry export failed (exit code 4)"}) {
        MNE_VERIFY2(run.err.find(reason) != std::string::npos, (std::string(reason) + "\n" + run.err).c_str());
    }
    const JSONArray tools = JSONDocument::from_json(run.out).object()["tools"].to_array();
    // The applications are no tools of the folder; only the one with a registry has a tool of its own
    for (const char* name : {"mne_tool_fails", "mne_tool_app_short", "mne_tool_not_executable", "mne_app_app_broken", "mne_app_app_missing"}) {
        MNE_VERIFY2(tool_named(tools, name).empty(), name);
    }
    MNE_VERIFY(!tool_named(tools, "mne_app_app_short").empty());

    Gateway gateway;
    MNE_VERIFY(gateway.start({"--tools-dir", mne::utf8_from_path(dir.path()), "--manifest", manifest.string(), "--apps-dir", mne::utf8_from_path(dir.path())}, true));
    const JSONObject ended = gateway.call("mne_app_app_short", JSONObject{{"command", "short.run"}});
    MNE_COMPARE(error_code(ended), std::string("failed"));
    MNE_VERIFY(ended["structuredContent"]["error"]["message"].to_string().find("ended before it opened its control channel") != std::string::npos);
    MNE_COMPARE(error_code(gateway.call("mne_instances", JSONObject{{"action", "launch"}, {"application", "mne_app_missing"}})), std::string("invalid_params"));
    MNE_COMPARE(gateway.finish(), 0);
#endif
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestMneMcp, MNE_TEST(commandLine), MNE_TEST(configuresClients), MNE_TEST(listsToolsWithoutApplications), MNE_TEST(checksProtocolVersionsAndMessages), MNE_TEST(servesTheInitializeHandshake), MNE_TEST(generatesToolsFromTheRegistry), MNE_TEST(observesAndIsRefusedUntilGranted), MNE_TEST(logsToolCalls), MNE_TEST(addressesControlsParametersAndCommands), MNE_TEST(reportsRegistryChangesAndResourceUpdates), MNE_TEST(waitsAndCancels), MNE_TEST(choosesAmongSeveralApplications), MNE_TEST(remembersRegistries), MNE_TEST(agentControlsTheScanService), MNE_TEST(describesItselfAndOffersTheTools), MNE_TEST(refusesToolsWithoutConsent), MNE_TEST(reportsProgressAndServesTasks), MNE_TEST(startsApplicationsOnDemand), MNE_TEST(leavesTheUsersInstanceAlone), MNE_TEST(reportsBrokenToolsAndApplications))
