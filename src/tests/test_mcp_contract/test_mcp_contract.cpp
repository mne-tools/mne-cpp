//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mcp_contract.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The MCP contract of every application: each real application started headless through mne_mcp, and
 *           every command of its registry listed with its description and schema, run with the examples of the
 *           registry, refused with invalid parameters with a hint and without a change, undone and redone where it
 *           is undoable, its job reporting progress and cancelled, and agents observing a user's instance until the
 *           user grants them to act (D40, D50).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/child_process.h"
#include "../common/mne_test.h"
#include <mne/base/json.h>
#include <mne/base/process.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/engine/application_instance.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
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

/** @return The folder of the programs next to the tests. */
std::filesystem::path bin_dir()
{
#if defined(_WIN32)
    return mne::executable_dir();
#else
    return mne::executable_dir() / ".." / "bin";
#endif
}

/** @return A program of the folder of the programs, plain or in its macOS bundle; empty if it is not built. */
std::filesystem::path program(std::string_view name)
{
    const std::filesystem::path dir = bin_dir();
    const std::string plain(name);
    std::error_code error;
    for (const std::filesystem::path& candidate : {dir / plain, dir / (plain + ".exe"), dir / (plain + ".app") / "Contents" / "MacOS" / plain}) {
        if (std::filesystem::is_regular_file(candidate, error)) {
            return candidate;
        }
    }
    return {};
}

/** @return Compact JSON of a value. */
std::string text_of(const JSONValue& value)
{
    if (value.is_object()) {
        return JSONDocument(value.to_object()).to_json(JSONDocument::Compact);
    }
    if (value.is_array()) {
        return JSONDocument(value.to_array()).to_json(JSONDocument::Compact);
    }
    return JSONDocument(JSONArray{value}).to_json(JSONDocument::Compact);
}

/** @return @p text shortened for a message. */
std::string shortened(std::string text, std::size_t length = 240)
{
    if (text.size() > length) {
        text.resize(length);
        text += "...";
    }
    return text;
}

/** Waits until @p predicate holds or @p timeout passes; @return whether it held. */
bool eventually(const std::function<bool()>& predicate, std::chrono::milliseconds timeout)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!predicate()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(50ms);
    }
    return true;
}

/** Sets an environment variable of this process. */
void set_environment(const std::string& name, const std::string& value)
{
#if defined(_WIN32)
    _putenv_s(name.c_str(), value.c_str());
#else
    setenv(name.c_str(), value.c_str(), 1); // NOLINT(concurrency-mt-unsafe): before the children start
#endif
}

/** Writes the administrator's policy of the test: updates are looked for at a port on this computer where nothing listens. */
bool write_policy(const std::filesystem::path& file)
{
    std::ofstream out(file, std::ios::binary);
    out << R"({"updates": {"url": "http://127.0.0.1:9/mne-cpp/latest"}})" << "\n";
    return static_cast<bool>(out);
}

/** @brief The outcome of a command run through mne_mcp: its result or its structured error, and the instance. */
struct Outcome
{
    bool ok = false;
    JSONValue result;
    std::string code;
    std::string message;
    std::string hint;
    std::string instance;
    bool launched = false;
};

/** @brief mne_mcp over stdio, as an MCP client: initialize, then tools/list and tools/call. */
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

    /** Starts mne_mcp with @p arguments in @p options (its working folder, which the applications it starts inherit). */
    [[nodiscard]] bool start(const StringList& arguments, ProcessOptions options)
    {
        m_process = std::make_unique<mne::test::ChildProcess>(program("mne_mcp"), arguments, std::move(options), mne::test::ChildInput::Writable);
        if (!m_process->wait_for_started(10s)) {
            return false;
        }
        const JSONObject initialized = request("initialize", JSONObject{{"protocolVersion", "2025-06-18"}, {"capabilities", JSONObject()}, {"clientInfo", JSONObject{{"name", "test_mcp_contract"}, {"version", "1"}}}});
        send_line(text_of(JSONObject{{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}}));
        return initialized.contains("result");
    }

    /** @return The response to a request, waiting up to @p timeout; an empty object if none came. */
    JSONObject request(std::string_view method, const JSONObject& params, std::chrono::milliseconds timeout = 240s)
    {
        const std::int64_t id = m_nextId++;
        send_line(text_of(JSONObject{{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", params}}));
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        for (;;) {
            take_lines();
            for (auto it = m_messages.begin(); it != m_messages.end(); ++it) {
                if ((*it)["id"].to_integer(-1) == id && !it->contains("method")) {
                    JSONObject found = *it;
                    m_messages.erase(it);
                    return found;
                }
            }
            // Notifications are not looked at
            std::erase_if(m_messages, [](const JSONObject& message) { return message.contains("method"); });
            if (std::chrono::steady_clock::now() >= deadline || !m_process->running()) {
                return {};
            }
            m_process->wait_for_more_output(m_process->output().size(), 50ms);
        }
    }

    /** @return The tools mne_mcp offers. */
    JSONArray tools()
    {
        return request("tools/list", JSONObject())["result"]["tools"].to_array(JSONArray());
    }

    /** @return The outcome of a tool call with these arguments. */
    Outcome call_tool(std::string_view tool, const JSONObject& arguments)
    {
        Outcome outcome;
        const JSONObject response = request("tools/call", JSONObject{{"name", tool}, {"arguments", arguments}});
        if (response.empty()) {
            outcome.code = "no_answer";
            outcome.message = std::format("mne_mcp did not answer{}", m_process->running() ? "" : " (it ended)");
            return outcome;
        }
        const JSONObject content = response["result"]["structuredContent"].to_object(JSONObject());
        outcome.instance = content["instance"].to_std_string();
        outcome.launched = content["launched"].to_bool(false);
        if (content.contains("error") || response.contains("error")) {
            const JSONObject error = content.contains("error") ? content["error"].to_object() : response["error"].to_object();
            outcome.code = error["code"].is_string() ? error["code"].to_std_string() : std::to_string(error["code"].to_integer());
            outcome.message = error["message"].to_std_string();
            outcome.hint = error["hint"].to_std_string();
            return outcome;
        }
        outcome.ok = true;
        outcome.result = content["result"];
        return outcome;
    }

    /** Closes standard input; @return whether mne_mcp ended. */
    bool finish()
    {
        m_process->close_input();
        return m_process->wait_for_finished(60s);
    }

private:
    void send_line(const std::string& line)
    {
        m_process->write(line + "\n");
    }

    void take_lines()
    {
        const std::string out = m_process->std_out();
        m_buffer += out.substr(std::min(m_read, out.size()));
        m_read = out.size();
        for (std::size_t end = m_buffer.find('\n'); end != std::string::npos; end = m_buffer.find('\n')) {
            const JSONDocument document = JSONDocument::from_json(std::string_view(m_buffer).substr(0, end));
            m_buffer.erase(0, end + 1);
            if (document.is_object()) {
                m_messages.push_back(document.object());
            }
        }
    }

    std::unique_ptr<mne::test::ChildProcess> m_process;
    std::size_t m_read = 0; /**< The part of the standard output in m_buffer already. */
    std::string m_buffer;
    std::vector<JSONObject> m_messages;
    std::int64_t m_nextId = 1;
};

/**
 * @brief What the contract of one application needs: how to reach it, its state, the data its examples name, the
 *        order of its commands, and the commands whose examples give a structured error in the contract, each with why.
 */
struct Contract
{
    std::string application;                                      /**< The application, e.g. mne_browse. */
    std::string executable;                                       /**< Its program, e.g. mne_launcher_gui. */
    std::string tool;                                             /**< Its tool of mne_mcp, e.g. mne_app_browse. */
    std::string state;                                            /**< The command whose result is its state, e.g. browse.info. */
    std::vector<std::string> ignored;                             /**< Keys of the state that change on their own. */
    std::vector<std::string> data;                                /**< Files under resources/data the examples need; without them the test skips. */
    std::map<std::string, std::string> files;                     /**< The files the examples name, by name in the working folder, from resources/data. */
    std::vector<std::string> first;                               /**< Commands that run first, in this order: what the other examples assume. */
    std::vector<std::string> last;                                /**< Commands that run last, in this order (closing). */
    std::map<std::string, std::string> failing;                   /**< Commands whose examples give a structured error here, with the reason. */
    std::map<std::string, std::string> skipped;                   /**< Commands not run, with the reason (they end the application). */
    std::set<std::string> complete;                               /**< Jobs that run to their end after the check of cancelling them: later examples need what they make. */
    std::string effectful;                                        /**< A command that changes the state, for the consent check. */
    JSONObject effectful_params;                                  /**< Its parameters. */
    std::vector<std::pair<std::string, std::string>> environment; /**< Environment of mne_mcp and the applications. */
};

/** @return @p value with the keys @p ignored left out, recursively. */
JSONValue comparable(const JSONValue& value, const std::vector<std::string>& ignored)
{
    if (value.is_object()) {
        JSONObject kept;
        for (const auto& [key, member] : value.to_object()) {
            if (std::ranges::find(ignored, key) == ignored.end()) {
                kept.insert(key, comparable(member, ignored));
            }
        }
        return JSONValue(std::move(kept));
    }
    if (value.is_array()) {
        JSONArray kept;
        for (const JSONValue& member : value.to_array()) {
            kept.append(comparable(member, ignored));
        }
        return JSONValue(std::move(kept));
    }
    return value;
}

/** @return @p example with one property of @p schema (the first with a type) of another type; none if no property has a type. */
std::optional<JSONObject> wrong_type(const JSONObject& schema, const JSONObject& example)
{
    for (const auto& [name, property] : schema["properties"].to_object(JSONObject())) {
        const std::string type = property["type"].to_std_string();
        if (type.empty()) {
            continue;
        }
        JSONObject wrong = example;
        wrong.remove(name);
        if (type == "string") {
            wrong.insert(name, 12345);
        } else if (type == "boolean") {
            wrong.insert(name, "yes");
        } else if (type == "array") {
            wrong.insert(name, "not a list");
        } else if (type == "object") {
            wrong.insert(name, 5);
        } else {
            wrong.insert(name, "not a number");
        }
        return wrong;
    }
    return std::nullopt;
}

/** @brief Runs the contract of one application and collects what fails. */
class ContractRun
{
public:
    explicit ContractRun(Contract contract)
    : m_contract(std::move(contract))
    {
    }

    /** @return The failures, one line each; empty if the contract holds. */
    [[nodiscard]] const std::vector<std::string>& failures() const
    {
        return m_failures;
    }

    /** @return Why the contract cannot run here (data or programs missing); empty if it can. */
    [[nodiscard]] std::string missing() const
    {
        if (program(m_contract.executable).empty() || program("mne_mcp").empty()) {
            return std::format("{} or mne_mcp is not built", m_contract.executable);
        }
        for (const std::string& file : m_contract.data) {
            if (std::error_code error; !std::filesystem::exists(resource_path("data") / file, error)) {
                return std::format("the test data {} is not there", file);
            }
        }
        return {};
    }

    /** Runs everything: the registry and the tool, the consent, every command. */
    void run()
    {
        if (!m_work.is_valid() || !prepare_files()) {
            fail("the working folder cannot be prepared");
            return;
        }
        // The applications and mne_mcp find each other's instance files in a settings folder of the test's own; the
        // update check of app.update.check asks a port on this computer where nothing listens, never the network
        set_environment("MNE_CPP_SETTINGS_DIR", utf8_from_path(m_work.path() / "settings"));
        const std::filesystem::path policy = m_work.path() / "policy.json";
        if (!write_policy(policy)) {
            fail("the policy file cannot be written");
            return;
        }
        set_environment("MNE_CPP_POLICY", utf8_from_path(policy));
        for (const auto& [name, value] : m_contract.environment) {
            set_environment(name, value);
        }
        if (!read_registry()) {
            return;
        }
        check_consent();
        check_commands();
        std::fprintf(stdout,
                     "%s: %zu commands, %zu run with %zu examples (%zu gave a result, %zu the stated error), %zu undone and redone, %zu jobs cancelled, %zu "
                     "invalid parameter sets refused; %zu failures\n",
                     m_contract.application.c_str(), m_registry.size(), m_run, m_examples, m_results, m_statedErrors, m_undone, m_cancelled, m_refused,
                     m_failures.size());
        for (const std::string& failure : m_failures) {
            std::fprintf(stdout, "  FAILURE %s\n", failure.c_str());
        }
    }

private:
    void fail(std::string message)
    {
        m_failures.push_back(std::move(message));
    }

    /** Copies the files the examples name into the working folder, where mne_mcp starts the applications. */
    bool prepare_files()
    {
        for (const auto& [name, source] : m_contract.files) {
            std::error_code error;
            const std::filesystem::path target = m_work.path() / name;
            std::filesystem::create_directories(target.parent_path(), error);
            // A copy, never a link: an example may write into the file it opened
            if (!std::filesystem::copy_file(resource_path("data") / source, target, std::filesystem::copy_options::overwrite_existing, error)) {
                fail(std::format("{} cannot be copied: {}", source, error.message()));
                return false;
            }
        }
        return true;
    }

    /** @return The arguments of mne_mcp: no command-line tools, the applications of its manifest next to it. */
    StringList gateway_arguments() const
    {
        return {"--no-tools", "--apps-dir", utf8_from_path(bin_dir()), "--read-root", utf8_from_path(m_work.path()), "--write-root", utf8_from_path(m_work.path()),
                "--timeout", "180", "--idle", "900"};
    }

    /** @return How mne_mcp and the applications run: in the working folder, offscreen. */
    ProcessOptions options() const
    {
        ProcessOptions made;
        made.working_dir = m_work.path();
        made.environment = {{"QT_QPA_PLATFORM", "offscreen"}};
        // The update settings are the person's (policy.json does not decide them), so app.update.settings changes them
        made.removed_environment = {"MNE_CPP_UPDATE_CHECK"};
        return made;
    }

    /** Reads the registry the application exports and checks what the gateway lists of it. */
    bool read_registry()
    {
        ProcessOptions exporting = options();
        exporting.timeout = 120s;
        const std::vector<std::string> arguments{"--registry-json"};
        const ProcessResult exported = run_process(program(m_contract.executable), arguments, exporting);
        const JSONDocument document = JSONDocument::from_json(exported.std_out);
        if (!document.is_object()) {
            fail(std::format("{} --registry-json gives no registry: {}", m_contract.executable, shortened(exported.std_err)));
            return false;
        }
        for (const JSONValue& value : document.object()["commands"].to_array(JSONArray())) {
            const JSONObject entry = value.to_object();
            if (!entry["id"].to_string().starts_with("control.")) {
                m_registry.emplace(entry["id"].to_std_string(), entry);
            }
        }
        Gateway gateway;
        if (!gateway.start(gateway_arguments(), options())) {
            fail("mne_mcp does not start");
            return false;
        }
        const JSONArray tools = gateway.tools();
        const auto tool = std::ranges::find_if(tools, [&](const JSONValue& t) { return t["name"].to_string() == m_contract.tool; });
        if (tool == tools.end()) {
            fail(std::format("mne_mcp offers no tool {}", m_contract.tool));
            return false;
        }
        const JSONObject input = (*tool)["inputSchema"].to_object();
        const JSONArray listed = input["properties"]["command"]["enum"].to_array(JSONArray());
        std::set<std::string> typed;
        for (const JSONValue& rule : input["allOf"].to_array(JSONArray())) {
            typed.insert(rule["if"]["properties"]["command"]["const"].to_std_string());
        }
        const std::string description = (*tool)["description"].to_std_string();
        for (const auto& [id, entry] : m_registry) {
            const bool hasParameters = !entry["params"]["properties"].to_object(JSONObject()).empty();
            // Listed, with its description and the JSON schema of its parameters
            if (!listed.contains(JSONValue(id))) {
                fail(std::format("{}: the tool {} does not list it", id, m_contract.tool));
            }
            if (entry["description"].to_string().empty()) {
                fail(std::format("{}: no description", id));
            } else if (description.find(std::format("[{};", id)) == std::string::npos && description.find(std::format("- {}", id)) == std::string::npos) {
                fail(std::format("{}: the tool's description does not describe it", id));
            }
            if (entry["params"]["type"].to_string() != "object") {
                fail(std::format("{}: its parameters are no JSON schema of an object", id));
            }
            if (hasParameters && !typed.contains(id)) {
                fail(std::format("{}: the tool gives no schema of its parameters", id));
            }
            // With parameters, an example of them
            if (hasParameters && entry["examples"].to_array(JSONArray()).empty()) {
                fail(std::format("{}: no example in the registry", id));
            }
        }
        static_cast<void>(gateway.finish());
        return true;
    }

    /** @return The outcome of a command of the application. */
    Outcome call(Gateway& gateway, const std::string& command, const JSONObject& params = {})
    {
        return gateway.call_tool(m_contract.tool, JSONObject{{"command", command}, {"params", params}, {"detail", "full"}});
    }

    /** @return The state of the application without what changes on its own, and the length of its undo history; none if it cannot be read. */
    std::optional<JSONValue> state(Gateway& gateway)
    {
        const Outcome read = call(gateway, m_contract.state);
        if (!read.ok) {
            return std::nullopt;
        }
        JSONObject both{{"state", comparable(read.result, m_contract.ignored)}};
        const Outcome inspected = call(gateway, "ui.inspect");
        if (inspected.ok) {
            both.insert("undo", static_cast<std::int64_t>(inspected.result["history"]["undo"].to_array(JSONArray()).size()));
        }
        return JSONValue(std::move(both));
    }

    /** Agents observe the user's instance until the user grants them to act, and cannot grant it themselves. */
    void check_consent()
    {
        mne::test::ChildProcess user(program(m_contract.executable), {"--headless", "--control"}, options());
        if (!user.wait_for_started(10s)) {
            fail("consent: the user's instance does not start");
            return;
        }
        const std::int64_t pid = user.process_id();
        if (!eventually([&] { return std::ranges::any_of(find_instances(), [&](const ApplicationInstance& found) { return found.pid == pid; }); }, 60s)) {
            fail("consent: the user's instance opens no control channel");
            user.kill();
            return;
        }
        {
            Gateway gateway;
            if (!gateway.start(gateway_arguments(), options())) {
                fail("consent: mne_mcp does not start");
                user.kill();
                return;
            }
            const Outcome observed = call(gateway, m_contract.state);
            if (!observed.ok || observed.launched) {
                fail(std::format("consent: observing the user's instance with {} gives {} '{}'", m_contract.state, observed.code, observed.message));
            }
            const std::optional<JSONValue> before = state(gateway);
            const Outcome refused = call(gateway, m_contract.effectful, m_contract.effectful_params);
            if (refused.ok || refused.code != "forbidden" || refused.message.empty()) {
                fail(std::format("consent: {} in the user's instance gives {} '{}', expected forbidden until the user grants agents to act", m_contract.effectful,
                                 refused.ok ? "a result" : refused.code, refused.message));
            }
            const Outcome granted = call(gateway, "app.grant_agents");
            if (granted.ok || granted.code != "forbidden") {
                fail(std::format("consent: an agent granted itself to act ({})", granted.ok ? "a result" : granted.code));
            }
            if (state(gateway) != before) {
                fail("consent: what agents were refused changed the state");
            }
            static_cast<void>(gateway.finish());
        }
        static_cast<void>(terminate_process(pid));
        if (!user.wait_for_finished(20s)) {
            user.kill();
        }
        // Its instance file is gone before the gateway of the commands looks for running instances
        static_cast<void>(eventually([&] { return std::ranges::none_of(find_instances(), [&](const ApplicationInstance& found) { return found.pid == pid; }); }, 20s));
    }

    /** @return The commands in the order they run: first, the others by id, last. */
    std::vector<std::string> order() const
    {
        std::vector<std::string> ordered;
        for (const std::string& id : m_contract.first) {
            if (m_registry.contains(id)) {
                ordered.push_back(id);
            }
        }
        for (const auto& [id, entry] : m_registry) {
            if (std::ranges::find(m_contract.first, id) == m_contract.first.end() && std::ranges::find(m_contract.last, id) == m_contract.last.end()) {
                ordered.push_back(id);
            }
        }
        for (const std::string& id : m_contract.last) {
            if (m_registry.contains(id)) {
                ordered.push_back(id);
            }
        }
        return ordered;
    }

    /** Runs every command: its invalid parameter sets, then its examples. */
    void check_commands()
    {
        for (const std::string& id : m_contract.first) {
            if (!m_registry.contains(id)) {
                fail(std::format("{} of the contract's order is no command of {}", id, m_contract.application));
            }
        }
        Gateway gateway;
        if (!gateway.start(gateway_arguments(), options())) {
            fail("mne_mcp does not start");
            return;
        }
        for (const std::string& id : order()) {
            if (m_contract.skipped.contains(id)) {
                continue;
            }
            check_command(gateway, id, m_registry.at(id));
        }
        static_cast<void>(gateway.finish());
    }

    /** @return The parameter sets of @p entry that must be refused: an unknown parameter, one of the wrong type, none of the required, a file to open that is not there. */
    std::vector<std::pair<std::string, JSONObject>> invalid_sets(const JSONObject& entry) const
    {
        std::vector<std::pair<std::string, JSONObject>> sets;
        const JSONObject& schema = entry["params"].to_object(JSONObject());
        const JSONArray examples = entry["examples"].to_array(JSONArray());
        const JSONObject example = examples.empty() ? JSONObject() : examples.first().to_object(JSONObject());
        if (!schema["additionalProperties"].to_bool(true)) {
            JSONObject unknown = example;
            unknown.insert("no_such_parameter", 1);
            sets.emplace_back("an unknown parameter", unknown);
        }
        if (std::optional<JSONObject> wrong = wrong_type(schema, example)) {
            sets.emplace_back("a parameter of the wrong type", *wrong);
        }
        if (!schema["required"].to_array(JSONArray()).empty()) {
            sets.emplace_back("no parameters although some are required", JSONObject());
        }
        // A file the command opens (an open dialog in the window: file filters, no save dialog) that is not there
        const JSONObject& hints = entry["ui_hints"].to_object(JSONObject());
        const bool opens = hints.contains("file_filters") && !hints["file_save"].to_bool(false) &&
            !entry["effects"].to_array(JSONArray()).contains(JSONValue("write_file"));
        if (opens && schema["properties"]["file"]["type"].to_string() == "string") {
            JSONObject missing = example;
            missing.remove("file");
            missing.insert("file", utf8_from_path(m_work.path() / "no-such-file.fif"));
            sets.emplace_back("a file that is not there", missing);
        }
        return sets;
    }

    void check_command(Gateway& gateway, const std::string& id, const JSONObject& entry)
    {
        ++m_run;
        // Invalid parameters: a structured error with a hint, and nothing changes
        for (const auto& [what, params] : invalid_sets(entry)) {
            const std::optional<JSONValue> before = state(gateway);
            const Outcome refused = call(gateway, id, params);
            if (refused.ok) {
                fail(std::format("{}: {} ({}) is not refused", id, what, text_of(params)));
                continue;
            }
            ++m_refused;
            if (refused.code.empty() || refused.message.empty() || refused.hint.empty()) {
                fail(std::format("{}: {} gives the error {} '{}' without a hint", id, what, refused.code, refused.message));
            }
            if (state(gateway) != before) {
                fail(std::format("{}: {} was refused but changed the state", id, what));
            }
        }
        // Its examples, or no parameters
        std::vector<JSONObject> examples;
        for (const JSONValue& example : entry["examples"].to_array(JSONArray())) {
            examples.push_back(example.to_object(JSONObject()));
        }
        if (examples.empty()) {
            examples.emplace_back();
        }
        for (const JSONObject& example : examples) {
            ++m_examples;
            run_example(gateway, id, entry, example);
        }
    }

    void run_example(Gateway& gateway, const std::string& id, const JSONObject& entry, const JSONObject& example)
    {
        const std::optional<JSONValue> before = state(gateway);
        const Outcome ran = call(gateway, id, example);
        if (ran.launched && m_launched) {
            fail(std::format("{}: the application had ended before it and was started again", id));
        }
        m_launched = m_launched || ran.launched;
        if (!ran.ok) {
            if (ran.code == "no_answer" || ran.code == "timeout") {
                fail(std::format("{} {}: {}", id, text_of(example), ran.message));
                return;
            }
            if (!m_contract.failing.contains(id)) {
                fail(std::format("{} {}: {} '{}' ('{}')", id, text_of(example), ran.code, ran.message, ran.hint));
            } else if (ran.hint.empty()) {
                fail(std::format("{} {}: the error {} '{}' has no hint", id, text_of(example), ran.code, ran.message));
            } else {
                ++m_statedErrors;
            }
            return;
        }
        ++m_results;
        if (m_contract.failing.contains(id)) {
            std::fprintf(stdout, "  note: %s %s gives a result; it is no failing example\n", id.c_str(), text_of(example).c_str());
        }
        if (entry["kind"].to_string() == "job") {
            check_job(gateway, id, ran.result, before);
            if (m_contract.complete.contains(id)) {
                complete_job(gateway, id, example);
            }
            return;
        }
        check_undo(gateway, id, example, before);
    }

    /** An undoable command: edit.undo takes it back, edit.redo makes it again. */
    void check_undo(Gateway& gateway, const std::string& id, const JSONObject& example, const std::optional<JSONValue>& before)
    {
        const std::optional<JSONValue> after = state(gateway);
        if (!before || !after || (*after)["undo"].to_integer(0) <= (*before)["undo"].to_integer(0) || id == "edit.redo") {
            return;
        }
        ++m_undone;
        const Outcome undone = call(gateway, "edit.undo");
        const std::optional<JSONValue> back = state(gateway);
        if (!undone.ok || !back || (*back)["state"] != (*before)["state"]) {
            fail(std::format("{} {}: edit.undo does not take it back{}", id, text_of(example), undone.ok ? "" : ": " + undone.message));
            std::fprintf(stdout, "    before: %s\n    undone: %s\n", shortened(text_of((*before)["state"]), 1500).c_str(),
                         back ? shortened(text_of((*back)["state"]), 1500).c_str() : "");
        }
        const Outcome redone = call(gateway, "edit.redo");
        const std::optional<JSONValue> again = state(gateway);
        if (!redone.ok || !again || (*again)["state"] != (*after)["state"]) {
            fail(std::format("{} {}: edit.redo does not make it again{}", id, text_of(example), redone.ok ? "" : ": " + redone.message));
        }
    }

    /** A job reports its state and progress and can be cancelled; a cancelled job changes nothing. */
    void check_job(Gateway& gateway, const std::string& id, const JSONValue& result, const std::optional<JSONValue>& before)
    {
        const std::string job = result["job"].is_string() ? result["job"].to_std_string() : std::to_string(result["job"].to_integer(-1));
        if (job.empty() || job == "-1") {
            fail(std::format("{}: no job id ({})", id, shortened(text_of(result))));
            return;
        }
        const Outcome running = call(gateway, "app.job", JSONObject{{"job", job}});
        if (!running.ok || !running.result.to_object(JSONObject()).contains("state") || !running.result.to_object(JSONObject()).contains("progress")) {
            fail(std::format("{}: app.job does not report the state and progress of its job: {}", id, running.ok ? shortened(text_of(running.result)) : running.message));
        }
        const Outcome cancelled = call(gateway, "app.cancel", JSONObject{{"job", job}});
        const Outcome ended = call(gateway, "app.job", JSONObject{{"job", job}, {"wait_s", 120}});
        const std::string finished = ended.result["state"].to_std_string();
        if (!cancelled.ok && finished != "done" && finished != "failed") {
            fail(std::format("{}: app.cancel of its job gives {} '{}'", id, cancelled.code, cancelled.message));
        }
        if (finished == "cancelled") {
            ++m_cancelled;
            if (state(gateway) != before) {
                fail(std::format("{}: its cancelled job changed the state", id));
            }
        } else if (finished != "done" && finished != "failed") {
            fail(std::format("{}: its job did not end after app.cancel ({})", id, shortened(text_of(ended.result))));
        }
    }

    /** Runs a job again to its end: what later examples need. */
    void complete_job(Gateway& gateway, const std::string& id, const JSONObject& example)
    {
        const Outcome ran = call(gateway, id, example);
        if (!ran.ok) {
            fail(std::format("{} {}: run again to its end it gives {} '{}'", id, text_of(example), ran.code, ran.message));
            return;
        }
        const std::string job = ran.result["job"].is_string() ? ran.result["job"].to_std_string() : std::to_string(ran.result["job"].to_integer(-1));
        const Outcome ended = call(gateway, "app.job", JSONObject{{"job", job}, {"wait_s", 600}});
        if (ended.result["state"].to_string() != "done") {
            fail(std::format("{} {}: its job ends {} ({})", id, text_of(example), ended.result["state"].to_std_string(), shortened(text_of(ended.result))));
        }
    }

    Contract m_contract;
    TemporaryDirectory m_work{"mcp-contract"};
    std::map<std::string, JSONObject> m_registry;
    std::vector<std::string> m_failures;
    bool m_launched = false;
    std::size_t m_run = 0;
    std::size_t m_examples = 0;
    std::size_t m_results = 0;
    std::size_t m_statedErrors = 0;
    std::size_t m_undone = 0;
    std::size_t m_cancelled = 0;
    std::size_t m_refused = 0;
};

/** @return The contract of an application on the shared frame: what every one of them does not run, and the end of the order. */
Contract frame_contract(std::string application, std::string tool, std::string state)
{
    Contract c;
    c.executable = application;
    c.application = std::move(application);
    c.tool = std::move(tool);
    c.state = std::move(state);
    c.skipped = {{"app.quit", "ends the application; the gateway stopping what it started is test_mne_mcp's (startsApplicationsOnDemand)"},
                 {"app.revoke_agents", "makes the agents observe only; the consent check covers observing"}};
    // Undo and redo of what came before, then the session: the first example of app.save writes the file app.open reads
    c.last = {"edit.undo", "edit.redo", "app.save", "app.open"};
    c.failing = {{"ui.tiles.undock", "a headless window opens no windows of its own; test_viz_application undocks with a window host"},
                 {"ui.tiles.dock", "docks only an undocked tile, which a headless window has none of"}};
    return c;
}

/** @return The contract of MNE Browse. */
Contract browse_contract()
{
    Contract c = frame_contract("mne_browse", "mne_app_browse", "browse.info");
    const std::string sample = "MNE-sample-data/MEG/sample/";
    c.data = {sample + "sample_audvis_raw.fif", sample + "sample_audvis-ave.fif", sample + "sample_audvis_ecg-proj.fif"};
    c.files = {{"sample_audvis_raw.fif", sample + "sample_audvis_raw.fif"},
               {"sample_audvis-ave.fif", sample + "sample_audvis-ave.fif"},
               {"sample_audvis_ecg-proj.fif", sample + "sample_audvis_ecg-proj.fif"}};
    // The recording, then what the loading examples read: the files the saving examples write
    c.first = {"browse.open", "browse.annotations.add", "browse.annotations.save", "browse.bads.save", "browse.events.save", "browse.average", "browse.covariance.raw"};
    c.last.insert(c.last.end(), {"browse.sample.open", "browse.close"});
    c.failing.insert({{"app.job", "MNE Browse runs no jobs: every command ends before it answers; app.job is checked on the jobs of MNE Analyze"},
                      {"app.cancel", "MNE Browse runs no job 1 to cancel; app.cancel is checked on the jobs of MNE Analyze"}});
    c.effectful = "browse.step";
    c.effectful_params = JSONObject{{"step", "filter"}};
    return c;
}

/** @return The contract of MNE Anonymize. */
Contract anonymize_contract()
{
    Contract c = frame_contract("mne_anonymize_gui", "mne_app_anonymize_gui", "anonymize.status");
    c.application = "mne_anonymize";
    const std::string sample = "MNE-sample-data/MEG/sample/";
    c.data = {sample + "sample_audvis_raw.fif"};
    c.files = {{"sample_audvis_raw.fif", sample + "sample_audvis_raw.fif"}};
    c.first = {"anonymize.open"};
    // Closed before the session is saved and opened again: the example closes file 1
    c.last.insert(c.last.begin() + 2, "anonymize.close");
    c.failing.insert({{"app.job", "MNE Anonymize runs no jobs: every command ends before it answers; app.job is checked on the jobs of MNE Analyze"},
                      {"app.cancel", "MNE Anonymize runs no job 1 to cancel; app.cancel is checked on the jobs of MNE Analyze"},
                      {"ui.sidebar.toggle", "MNE Anonymize has no side panel (no rail); MNE Browse and MNE Analyze toggle theirs"}});
    c.effectful = "anonymize.options";
    c.effectful_params = JSONObject{{"brute", true}};
    return c;
}

/** @return The contract of MNE Digitize. */
Contract digitize_contract()
{
    Contract c = frame_contract("mne_digitize", "mne_app_digitize", "digitize.status");
    const std::string sample = "MNE-sample-data/";
    c.data = {sample + "MEG/sample/sample_audvis_raw.fif", sample + "MEG/sample/sample_audvis_raw-trans.fif", sample + "subjects/sample/bem/sample-head.fif"};
    c.files = {{"sample_audvis_raw.fif", sample + "MEG/sample/sample_audvis_raw.fif"},
               {"sample_audvis_raw-trans.fif", sample + "MEG/sample/sample_audvis_raw-trans.fif"},
               {"sample-head.fif", sample + "subjects/sample/bem/sample-head.fif"}};
    // The simulated digitizer, the electrodes and coils, points taken and saved: what the other examples edit and load
    c.first = {"digitize.connect", "digitize.montage", "digitize.hpi_coils", "digitize.take", "digitize.save", "digitize.save_bids", "digitize.verify", "digitize.skip"};
    // Points removed and cleared, the digitizer disconnected only once nothing else needs them
    c.last.insert(c.last.begin(), {"digitize.remove", "digitize.clear", "digitize.disconnect"});
    c.failing.insert({{"app.job", "MNE Digitize runs no jobs: every command ends before it answers; app.job is checked on the jobs of MNE Analyze"},
                      {"app.cancel", "MNE Digitize runs no job 1 to cancel; app.cancel is checked on the jobs of MNE Analyze"},
                      {"ui.sidebar.toggle", "MNE Digitize has no side panel (no rail); MNE Browse and MNE Analyze toggle theirs"},
                      {"digitize.connect", "its second example is a Polhemus Fastrak on a serial port, which the test machine has not; the first, the simulated digitizer, connects"}});
    c.effectful = "digitize.thresholds";
    c.effectful_params = JSONObject{{"head_shape_mm", 30}};
    return c;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestMcpContract
 *
 * @brief The MCP contract of every application, one test function each.
 */
class TestMcpContract
{
public:
    void anonymize();
    void browse();
    void digitize();

private:
    static void check(Contract contract);
};

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void TestMcpContract::check(Contract contract)
{
    ContractRun run(std::move(contract));
    if (const std::string missing = run.missing(); !missing.empty()) {
        MNE_SKIP(missing);
    }
    run.run();
    MNE_VERIFY2(run.failures().empty(), std::format("{} failures of the contract (listed above)", run.failures().size()));
}

//=============================================================================================================

void TestMcpContract::anonymize()
{
    check(anonymize_contract());
}

//=============================================================================================================

void TestMcpContract::browse()
{
    check(browse_contract());
}

//=============================================================================================================

void TestMcpContract::digitize()
{
    check(digitize_contract());
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestMcpContract, MNE_TEST(anonymize), MNE_TEST(browse), MNE_TEST(digitize))
