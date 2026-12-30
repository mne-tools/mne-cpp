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
#include "../common/launcher_repository.h"
#include "../common/mne_test.h"
#include "../common/windows_children.h"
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
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <tuple>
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

/** The variable that makes this program end at once: it stands in for an application that MNE Launcher opens. */
constexpr const char* kChildVariable = "MNE_TEST_MCP_CONTRACT_CHILD";

/** The file name of this program. */
#if defined(_WIN32)
constexpr const char* kSelf = "test_mcp_contract.exe";
#else
constexpr const char* kSelf = "test_mcp_contract";
#endif

/**
 * Writes the administrator's policy of the test: updates are looked for at a port on this computer where nothing
 * listens; @p policy adds to it (the channels of MNE Launcher).
 */
bool write_policy(const std::filesystem::path& file, JSONObject policy)
{
    policy.insert("updates", JSONObject{{"url", "http://127.0.0.1:9/mne-cpp/latest"}});
    std::ofstream out(file, std::ios::binary);
    out << JSONDocument(policy).to_json() << "\n";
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

    /** @return The response to a request, waiting at most until the deadline of the test's time limit; an empty object if none came. */
    JSONObject request(std::string_view method, const JSONObject& params)
    {
        const std::int64_t id = m_nextId++;
        send_line(text_of(JSONObject{{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", params}}));
        const auto deadline = mne::test::deadline();
        for (;;) {
            // The output seen before it is taken: what arrives meanwhile ends the wait below at once
            const std::size_t seen = m_process->output_size();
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
            m_process->wait_for_more_output(seen, 50ms);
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
        // Only what is new: the output of a contract grows to tens of megabytes
        const std::string out = m_process->std_out_after(m_read);
        m_buffer += out;
        m_read += out.size();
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
    std::string application;                                                       /**< The application, e.g. mne_browse. */
    std::string executable;                                                        /**< Its program, e.g. mne_launcher_gui. */
    std::string tool;                                                              /**< Its tool of mne_mcp, e.g. mne_app_browse. */
    std::string state;                                                             /**< The command whose result is its state, e.g. browse.info. */
    std::vector<std::string> ignored;                                              /**< Keys of the state that change on their own. */
    std::vector<std::string> data;                                                 /**< Files under resources/data the examples need; without them the test skips. */
    std::map<std::string, std::string> files;                                      /**< The files the examples name, by name in the working folder, from resources/data. */
    std::map<std::string, std::string> texts;                                      /**< Text files the examples name, by name in the working folder, with their content. */
    std::vector<std::string> first;                                                /**< Commands that run first, in this order: what the other examples assume. */
    std::vector<std::string> last;                                                 /**< Commands that run last, in this order (closing). */
    std::map<std::string, std::string> failing;                                    /**< Commands whose examples give a structured error here, with the reason. */
    std::map<std::string, std::string> skipped;                                    /**< Commands not run, with the reason (they end the application). */
    std::vector<std::pair<std::string, JSONObject>> setup;                         /**< Commands with parameters that prepare the state before the checks (no examples). */
    std::set<std::string> complete;                                                /**< Jobs that run to their end after the check of cancelling them: later examples need what they make. */
    std::string effectful;                                                         /**< A command that changes the state, for the consent check. */
    JSONObject effectful_params;                                                   /**< Its parameters. */
    std::vector<std::pair<std::string, std::string>> environment;                  /**< Environment of mne_mcp and the applications; ${work} is the working folder. */
    std::string folder;                                                            /**< The folder in the working folder where the applications start; empty for the working folder. */
    std::function<bool(const std::filesystem::path&, JSONObject&)> prepare;        /**< Writes what the examples need into the working folder and adds to the policy; none if nothing. */
    bool consolidated = false;                                                     /**< Served by mne_command (action "run") of mne_mcp instead of a tool of its own: MNE Scan. */
    std::vector<std::string> registry_arguments{"--registry-json"};                /**< How the program exports its registry; ${work} is the working folder. */
    std::string registry_file;                                                     /**< The file it exports it to, relative to the working folder; empty for its standard output. */
    std::vector<std::string> user{"--headless", "--control"};                      /**< How the user's instance of the consent check starts. */
    std::string grant = "app.grant_agents";                                        /**< The command with which the user grants agents to act, which agents may not run; empty if there is none. */
    std::vector<std::string> service;                                              /**< How the instance of the checks starts (the operator's acquisition service); empty: mne_mcp starts it; ${work} is the working folder. */
    std::vector<std::tuple<std::string, JSONObject, std::string>> refused;         /**< Commands refused with this error code whatever the consent (the operator's decisions in MNE Scan). */
    std::map<std::string, std::vector<std::pair<std::string, JSONObject>>> before; /**< Commands with parameters run before the checks of a command: what its examples need then. */
    std::map<std::string, std::string> window_only;                                /**< Menu entries that are no registry command (agents reach them with ui.invoke only), with the reason. */
    std::vector<std::string> sources;                                              /**< Its source folders under src/apps, whose buttons, menus and keys run commands by id. */
    std::map<std::string, std::string> internal;                                   /**< Ids its sources run that are no command of it, with the reason (a method of the control channel, ...). */
};

/**
 * @return The command ids that the sources under @p folder run by name (run("id"), call("id"), trigger("id"),
 *         invoke("id")), each with the first file that does; empty if the folder is not there.
 */
std::map<std::string, std::string> commands_run_in(const std::filesystem::path& folder)
{
    std::map<std::string, std::string> ids;
    std::error_code error;
    if (!std::filesystem::is_directory(folder, error)) {
        return ids;
    }
    static const std::regex pattern(R"re((?:run|call|trigger|invoke)\("([a-z_]+(?:\.[a-z_0-9]+)+)")re");
    for (const auto& entry : std::filesystem::recursive_directory_iterator(folder, error)) {
        if (entry.path().extension() != ".cpp") {
            continue;
        }
        std::ifstream stream(entry.path());
        const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
        for (auto it = std::sregex_iterator(text.begin(), text.end(), pattern); it != std::sregex_iterator(); ++it) {
            ids.emplace((*it)[1].str(), utf8_from_path(std::filesystem::relative(entry.path(), folder, error)));
        }
    }
    return ids;
}

/** @return @p value without what @p ignored names: keys anywhere, or JSON pointers ("/view/time"), recursively. */
JSONValue comparable(const JSONValue& value, const std::vector<std::string>& ignored, const std::string& pointer = {})
{
    if (value.is_object()) {
        JSONObject kept;
        for (const auto& [key, member] : value.to_object()) {
            const std::string at = pointer + "/" + key;
            if (std::ranges::find(ignored, key) == ignored.end() && std::ranges::find(ignored, at) == ignored.end()) {
                kept.insert(key, comparable(member, ignored, at));
            }
        }
        return JSONValue(std::move(kept));
    }
    if (value.is_array()) {
        JSONArray kept;
        for (std::size_t i = 0; i < value.to_array().size(); ++i) {
            kept.append(comparable(value.to_array().at(i), ignored, std::format("{}/{}", pointer, i)));
        }
        return JSONValue(std::move(kept));
    }
    return value;
}

/** @return Where @p a and @p b first differ, as a JSON pointer with both values; empty if they are equal. */
std::string first_difference(const JSONValue& a, const JSONValue& b, const std::string& pointer = {})
{
    if (a.is_object() && b.is_object()) {
        std::set<std::string> keys;
        for (const auto& [key, member] : a.to_object()) {
            keys.insert(key);
        }
        for (const auto& [key, member] : b.to_object()) {
            keys.insert(key);
        }
        for (const std::string& key : keys) {
            if (std::string found = first_difference(a[key], b[key], pointer + "/" + key); !found.empty()) {
                return found;
            }
        }
        return {};
    }
    if (a.is_array() && b.is_array() && a.to_array().size() == b.to_array().size()) {
        for (std::size_t i = 0; i < a.to_array().size(); ++i) {
            if (std::string found = first_difference(a.to_array().at(i), b.to_array().at(i), std::format("{}/{}", pointer, i)); !found.empty()) {
                return found;
            }
        }
        return {};
    }
    return a == b ? std::string() : std::format("{}: {} instead of {}", pointer.empty() ? "/" : pointer, shortened(text_of(b), 120), shortened(text_of(a), 120));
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
        JSONObject administered;
        if (m_contract.prepare && !m_contract.prepare(m_work.path(), administered)) {
            fail("the working folder cannot be prepared");
            return;
        }
        if (!write_policy(policy, administered)) {
            fail("the policy file cannot be written");
            return;
        }
        set_environment("MNE_CPP_POLICY", utf8_from_path(policy));
        // The update settings follow the contract's policy file, not the CI runner that runs the test (CI=true
        // makes them managed by CI)
        set_environment("CI", "0");
        for (const auto& [name, value] : m_contract.environment) {
            set_environment(name, expanded(value));
        }
        // Where a long contract is, with the time since the test started, so one ended at its TIMEOUT shows how far it got
        const auto phase = [this](const char* name) {
            std::fprintf(stdout, "%s: %s at %lld s\n", m_contract.application.c_str(), name,
                         static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - mne::test::started()).count()));
        };
        phase("the registry");
        if (!read_registry()) {
            return;
        }
        phase("the consent");
        check_consent();
        phase("the commands");
        check_commands();
        phase("the end");
        end_the_rest();
        std::fprintf(stdout,
                     "%s: %zu commands, %zu run with %zu examples (%zu gave a result, %zu the stated error), %zu undone and redone, %zu jobs cancelled, %zu "
                     "invalid parameter sets refused, %zu menu entries (%zu window commands, run by ui.invoke), %zu commands its sources run, %zu tiles revealed, "
                     "%zu tools chosen, %zu View > Tiles entries run; %zu failures\n",
                     m_contract.application.c_str(), m_registry.size(), m_run, m_examples, m_results, m_statedErrors, m_undone, m_cancelled, m_refused,
                     m_menuEntries, m_windowCommands, m_sourceCommands, m_revealed, m_tools, m_menuRun, m_failures.size());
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
        for (const auto& [name, text] : m_contract.texts) {
            std::error_code error;
            std::filesystem::create_directories((m_work.path() / name).parent_path(), error);
            std::ofstream out(m_work.path() / name, std::ios::binary);
            out << text;
            if (!out) {
                fail(std::format("{} cannot be written", name));
                return false;
            }
        }
        return true;
    }

    /** @return @p text with ${work} replaced by the working folder. */
    std::string expanded(std::string text) const
    {
        if (const std::size_t at = text.find("${work}"); at != std::string::npos) {
            text.replace(at, 7, utf8_from_path(m_work.path()));
        }
        return text;
    }

    /** Ends what still runs in the test's settings folder once mne_mcp has ended (it ends what it started). */
    void end_the_rest()
    {
        for (const ApplicationInstance& left : find_instances()) {
            std::fprintf(stdout, "  note: %s (%lld) still ran after the gateway ended; ended\n", left.application.c_str(), static_cast<long long>(left.pid));
            static_cast<void>(terminate_process(left.pid));
        }
    }

    /**
     * @return The arguments of mne_mcp: no command-line tools, the applications of its manifest next to it; it waits
     *         for an application's reply (a job that app.job waits for) and keeps an idle application as long as the
     *         test may take.
     */
    StringList gateway_arguments() const
    {
        const std::string limit = std::to_string(mne::test::time_limit().count());
        return {"--no-tools", "--apps-dir", utf8_from_path(bin_dir()), "--read-root", utf8_from_path(m_work.path()), "--write-root", utf8_from_path(m_work.path()),
                "--timeout", limit, "--idle", limit};
    }

    /** @return The wait_s of app.job: until the deadline of the test's time limit. */
    static std::int64_t job_wait()
    {
        return std::max<std::int64_t>(1, mne::test::time_left().count());
    }

    /** @return How mne_mcp and the applications run: in the working folder, offscreen. */
    ProcessOptions options() const
    {
        ProcessOptions made;
        made.working_dir = m_work.path() / m_contract.folder;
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
        std::vector<std::string> arguments;
        for (const std::string& argument : m_contract.registry_arguments) {
            arguments.push_back(expanded(argument));
        }
        const ProcessResult exported = run_process(program(m_contract.executable), arguments, exporting);
        std::string text = exported.std_out;
        if (!m_contract.registry_file.empty()) {
            std::ifstream in(m_work.path() / m_contract.registry_file, std::ios::binary);
            text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        const JSONDocument document = JSONDocument::from_json(text);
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
            // Listed, with its description and the JSON schema of its parameters (mne_command describes them, once the
            // application runs: check_described())
            if (!m_contract.consolidated && !listed.contains(JSONValue(id))) {
                fail(std::format("{}: the tool {} does not list it", id, m_contract.tool));
            }
            if (entry["description"].to_string().empty()) {
                fail(std::format("{}: no description", id));
            } else if (!m_contract.consolidated && description.find(std::format("[{};", id)) == std::string::npos &&
                       description.find(std::format("- {}", id)) == std::string::npos) {
                fail(std::format("{}: the tool's description does not describe it", id));
            }
            if (entry["params"]["type"].to_string() != "object") {
                fail(std::format("{}: its parameters are no JSON schema of an object", id));
            }
            if (!m_contract.consolidated && hasParameters && !typed.contains(id)) {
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
        JSONObject arguments{{"command", command}, {"params", params}, {"detail", "full"}};
        if (m_contract.consolidated) {
            arguments.insert("action", "run");
        }
        return gateway.call_tool(m_contract.tool, arguments);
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
        mne::test::ChildProcess user(program(m_contract.executable), m_contract.user, options());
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
            // The refusal says what the command does; only MNE Scan has an acquisition to start or stop
            if (!refused.ok && refused.message.contains("acquisition") && m_contract.application != "mne_scan") {
                fail(std::format("consent: the refusal of {} speaks of an acquisition {} has not: '{}'", m_contract.effectful, m_contract.application, refused.message));
            }
            if (!m_contract.grant.empty()) {
                const Outcome granted = call(gateway, m_contract.grant);
                if (granted.ok || granted.code != "forbidden") {
                    fail(std::format("consent: an agent granted itself to act ({})", granted.ok ? "a result" : granted.code));
                }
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
        // The operator's service, which agents may act in (MNE Scan): mne_mcp would start one where they observe only
        std::unique_ptr<mne::test::ChildProcess> service;
        if (!m_contract.service.empty()) {
            std::vector<std::string> arguments;
            for (const std::string& argument : m_contract.service) {
                arguments.push_back(expanded(argument));
            }
            service = std::make_unique<mne::test::ChildProcess>(program(m_contract.executable), arguments, options());
            const std::int64_t pid = service->wait_for_started(10s) ? service->process_id() : 0;
            if (pid == 0 ||
                !eventually([&] { return std::ranges::any_of(find_instances(), [&](const ApplicationInstance& found) { return found.pid == pid; }); }, 60s)) {
                fail("the service does not start or opens no control channel");
                service->kill();
                return;
            }
        }
        Gateway gateway;
        if (!gateway.start(gateway_arguments(), options())) {
            fail("mne_mcp does not start");
            return;
        }
        if (m_contract.consolidated) {
            check_described(gateway);
        }
        check_refused(gateway);
        check_ui(gateway);
        check_workbench(gateway);
        for (const auto& [id, params] : m_contract.setup) {
            if (const Outcome prepared = call(gateway, id, params); !prepared.ok) {
                fail(std::format("the setup {} {} gives {} '{}'", id, text_of(params), prepared.code, prepared.message));
            } else if (prepared.result["job"].is_string()) {
                static_cast<void>(call(gateway, "app.job", JSONObject{{"job", prepared.result["job"]}, {"wait_s", job_wait()}}));
            }
        }
        for (const std::string& id : order()) {
            if (m_contract.skipped.contains(id)) {
                continue;
            }
            check_command(gateway, id, m_registry.at(id));
        }
        static_cast<void>(gateway.finish());
        if (service) {
            static_cast<void>(terminate_process(service->process_id()));
            if (!service->wait_for_finished(20s)) {
                service->kill();
            }
        }
    }

    /** mne_command describes every command of a consolidated application with its description, schema and examples. */
    void check_described(Gateway& gateway)
    {
        for (const auto& [id, entry] : m_registry) {
            const Outcome described = gateway.call_tool(m_contract.tool, JSONObject{{"action", "describe"}, {"command", id}});
            const JSONObject got = described.result["entry"].is_object() ? described.result["entry"].to_object() : described.result.to_object(JSONObject());
            if (!described.ok) {
                fail(std::format("{}: {} does not describe it ({} '{}')", id, m_contract.tool, described.code, described.message));
            } else if (got["description"].to_string() != entry["description"].to_string() || got["params"] != entry["params"]) {
                fail(std::format("{}: {} describes it otherwise than the registry ({})", id, m_contract.tool, shortened(text_of(described.result))));
            }
        }
    }

    /** Adds the entries of the menus @p items under @p path to @p entries: id, path and shortcut, depth first. */
    static void menu_entries(const JSONArray& items, const std::string& path, std::vector<std::tuple<std::string, std::string, std::string>>& entries)
    {
        for (const JSONValue& item : items) {
            const std::string label = path + "/" + item["label"].to_std_string();
            if (!item["children"].to_array(JSONArray()).empty()) {
                menu_entries(item["children"].to_array(), label, entries);
            } else if (!item["id"].to_string().empty()) {
                entries.emplace_back(item["id"].to_std_string(), label, item["shortcut"].to_std_string());
            }
        }
    }

    /**
     * What a person reaches is what an agent reaches: every entry of the menus is a registry command or a command of
     * the window's palette (ui.commands), which ui.invoke runs, else an entry the contract states the reason of; no
     * two entries share a shortcut; ui.invoke refuses a command the window does not know.
     */
    void check_ui(Gateway& gateway)
    {
        if (!m_registry.contains("ui.menus")) {
            return;
        }
        const Outcome menus = call(gateway, "ui.menus");
        const Outcome palette = call(gateway, "ui.commands");
        if (!menus.ok || !palette.ok) {
            fail(std::format("ui: ui.menus or ui.commands gives no result ({} '{}')", menus.ok ? palette.code : menus.code, menus.ok ? palette.message : menus.message));
            return;
        }
        std::set<std::string> invocable;
        for (const JSONValue& command : palette.result["commands"].to_array(JSONArray())) {
            invocable.insert(command["id"].to_std_string());
        }
        std::vector<std::tuple<std::string, std::string, std::string>> entries;
        menu_entries(menus.result["menus"].to_array(JSONArray()), {}, entries);
        std::map<std::string, std::string> shortcuts;
        for (const auto& [id, path, shortcut] : entries) {
            ++m_menuEntries;
            if (!m_registry.contains(id)) {
                ++m_windowCommands;
            }
            if (!m_registry.contains(id) && !invocable.contains(id) && !m_contract.window_only.contains(id)) {
                fail(std::format("ui: the menu entry {} ({}) is no command agents can run", path, id));
            }
            if (!shortcut.empty()) {
                if (const auto [at, added] = shortcuts.emplace(shortcut, id); !added && at->second != id) {
                    fail(std::format("ui: {} and {} share the shortcut {}", at->second, id, shortcut));
                }
            }
        }
        for (const auto& [id, reason] : m_contract.window_only) {
            if (std::ranges::none_of(entries, [&id](const auto& entry) { return std::get<0>(entry) == id; })) {
                fail(std::format("ui: {} of the window-only entries of the contract is in no menu", id));
            }
        }
        // What the window's buttons, menus and keys run by id is a command of the application or of the window
        for (const std::string& folder : m_contract.sources) {
            const std::filesystem::path root = std::filesystem::path(MNE_CONTRACT_APPS_DIR) / folder;
            const std::map<std::string, std::string> used = commands_run_in(root);
            if (used.empty()) {
                std::fprintf(stdout, "%s: the sources of %s are not here (%s); the commands they run are not checked\n", m_contract.application.c_str(), folder.c_str(),
                             utf8_from_path(root).c_str());
                continue;
            }
            for (const auto& [id, file] : used) {
                ++m_sourceCommands;
                if (!m_registry.contains(id) && !invocable.contains(id) && !m_contract.window_only.contains(id) && !m_contract.internal.contains(id)) {
                    fail(std::format("ui: {}/{} runs {}, which is no command of {}", folder, file, id, m_contract.application));
                }
            }
            for (const auto& [id, reason] : m_contract.internal) {
                if (!used.contains(id)) {
                    fail(std::format("ui: {} of the internal ids of the contract is run nowhere in {}", id, folder));
                }
            }
        }
        const std::optional<JSONValue> before = state(gateway);
        const Outcome unknown = call(gateway, "ui.invoke", JSONObject{{"command", "no.such.command"}});
        if (unknown.ok || unknown.hint.empty()) {
            fail(std::format("ui: ui.invoke of a command the window does not know gives {} '{}'", unknown.ok ? "a result" : unknown.code, unknown.message));
        }
        if (state(gateway) != before) {
            fail("ui: ui.invoke of a command the window does not know changed the state");
        }
    }

    /**
     * The workbench a person works with besides the commands: every tool of the palette is a command tool.<id> and a
     * control of ui.controls.list ("tools"); choosing it makes it the active one, and the context bar ("context")
     * shows its options; every entry of View > Tiles hides its tile through ui.invoke and shows it again; the views
     * gathered as tabs (ui.layout.tabs), ui.layout.next brings the next one to the front.
     */
    void check_workbench(Gateway& gateway)
    {
        if (!m_registry.contains("ui.tool.list")) {
            return;
        }
        const Outcome listed = call(gateway, "ui.tool.list");
        const JSONArray tools = listed.result["tools"].to_array(JSONArray());
        if (!listed.ok) {
            fail(std::format("workbench: ui.tool.list gives {} '{}'", listed.code, listed.message));
        }
        const Outcome palette = call(gateway, "ui.controls.list", JSONObject{{"surface", "tools"}});
        std::set<std::string> controls;
        for (const JSONValue& control : palette.result["surfaces"].to_array(JSONArray()).empty() ? JSONArray() : palette.result["surfaces"].to_array().first()["controls"].to_array(JSONArray())) {
            controls.insert(control["key"].to_std_string());
        }
        for (const JSONValue& tool : tools) {
            const std::string id = tool["id"].to_std_string();
            ++m_tools;
            if (!m_registry.contains("tool." + id)) {
                fail(std::format("workbench: the tool {} of the palette is no command tool.{}", id, id));
                continue;
            }
            if (!controls.contains("tool." + id)) {
                fail(std::format("workbench: the tool {} is no control of the palette in ui.controls.list (\"tools\")", id));
            }
            if (const Outcome chosen = call(gateway, "tool." + id); !chosen.ok || chosen.result["active"].to_std_string() != id) {
                fail(std::format("workbench: tool.{} gives {} (active '{}')", id, chosen.ok ? "a result" : chosen.code, chosen.result["active"].to_std_string()));
                continue;
            }
            // The context bar shows the options of the active tool, each as a control
            const JSONArray options = tool["options"].to_array(JSONArray());
            if (options.empty()) {
                continue;
            }
            const Outcome context = call(gateway, "ui.controls.list", JSONObject{{"surface", "context"}});
            const JSONArray surfaces = context.result["surfaces"].to_array(JSONArray());
            const JSONArray shown = surfaces.empty() ? JSONArray() : surfaces.first()["controls"].to_array(JSONArray());
            for (const JSONValue& option : options) {
                const std::string key = option["key"].to_std_string();
                if (std::ranges::none_of(shown, [&key](const JSONValue& control) { return control["key"].to_std_string() == key; })) {
                    fail(std::format("workbench: the context bar of the tool {} does not show its option {} ({} '{}')", id, key, context.ok ? "listed" : context.code, context.message));
                }
            }
        }
        if (!tools.empty()) {
            static_cast<void>(call(gateway, "tool." + tools.first()["id"].to_std_string()));
        }
        // View > Tiles: the menu's entries, run as a person runs them, hide their tile and show it again
        const Outcome menus = call(gateway, "ui.menus");
        std::set<std::string> enabled;
        for (const JSONValue& command : call(gateway, "ui.commands").result["commands"].to_array(JSONArray())) {
            if (command["enabled"].to_bool(true)) {
                enabled.insert(command["id"].to_std_string());
            }
        }
        std::vector<std::tuple<std::string, std::string, std::string>> entries;
        menu_entries(menus.result["menus"].to_array(JSONArray()), {}, entries);
        for (const auto& [id, path, shortcut] : entries) {
            // An entry that does not apply now (the last tile shown, an undocked one) is not run
            if (!id.starts_with("arrange.tile.") || m_registry.contains(id) || !enabled.contains(id)) {
                continue;
            }
            const std::string tile = id.substr(13);
            const auto hidden = [&]() {
                const Outcome inspected = call(gateway, "ui.inspect");
                const JSONArray list = inspected.result["layout"]["layout"]["hidden"].to_array(JSONArray());
                return std::ranges::any_of(list, [&tile](const JSONValue& item) { return item.to_std_string() == tile; });
            };
            const bool before = hidden();
            const Outcome first = call(gateway, "ui.invoke", JSONObject{{"command", id}});
            const bool between = hidden();
            const Outcome second = call(gateway, "ui.invoke", JSONObject{{"command", id}});
            ++m_menuRun;
            if (!first.ok || !second.ok || between == before || hidden() != before) {
                fail(std::format("workbench: {} ({}) through ui.invoke does not {} the tile and back ({} '{}')", path, id, before ? "show" : "hide",
                                 first.ok ? second.code : first.code, first.ok ? second.message : first.message));
            }
        }
        // Tabs: the views of the layout in one stack, the next one brought to the front
        const Outcome tiles = call(gateway, "ui.tiles.list");
        const std::size_t visible = static_cast<std::size_t>(std::ranges::count_if(tiles.result["tiles"].to_array(JSONArray()), [](const JSONValue& tile) {
            return !tile["hidden"].to_bool(false) && !tile["undocked"].to_bool(false);
        }));
        if (visible >= 2 && m_registry.contains("ui.layout.tabs") && m_registry.contains("ui.layout.next")) {
            const Outcome stacked = call(gateway, "ui.layout.tabs");
            const std::string front = call(gateway, "ui.inspect").result["focused"].to_std_string();
            const Outcome next = call(gateway, "ui.layout.next");
            const std::string now = call(gateway, "ui.inspect").result["focused"].to_std_string();
            if (!stacked.ok || !next.ok || now == front) {
                fail(std::format("workbench: in one stack of tabs ui.layout.next leaves '{}' in front ({} '{}')", front, stacked.ok ? next.code : stacked.code,
                                 stacked.ok ? next.message : stacked.message));
            }
            static_cast<void>(call(gateway, "ui.layout.reset"));
        }
    }

    /** What is refused whatever the consent (the operator's decisions in MNE Scan): the stated error with a hint, and nothing changes. */
    void check_refused(Gateway& gateway)
    {
        for (const auto& [id, params, code] : m_contract.refused) {
            const std::optional<JSONValue> before = state(gateway);
            const Outcome refused = call(gateway, id, params);
            if (refused.ok || refused.code != code || refused.hint.empty()) {
                fail(std::format("{} {}: gives {} '{}' ('{}'), expected the error {} with a hint", id, text_of(params), refused.ok ? "a result" : refused.code,
                                 refused.message, refused.hint, code));
            } else {
                ++m_refused;
            }
            if (state(gateway) != before) {
                fail(std::format("{} {}: refused, it changed the state", id, text_of(params)));
            }
        }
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
            const auto named = std::ranges::find_if(examples, [](const JSONValue& e) { return e.to_object(JSONObject()).contains("file"); });
            JSONObject missing = named == examples.end() ? example : named->to_object();
            missing.remove("file");
            missing.insert("file", utf8_from_path(m_work.path() / "no-such-file.fif"));
            sets.emplace_back("a file that is not there", missing);
        }
        return sets;
    }

    void check_command(Gateway& gateway, const std::string& id, const JSONObject& entry)
    {
        ++m_run;
        if (const auto prepared = m_contract.before.find(id); prepared != m_contract.before.end()) {
            for (const auto& [command, params] : prepared->second) {
                if (const Outcome ran = call(gateway, command, params); !ran.ok) {
                    fail(std::format("{} {} before {} gives {} '{}'", command, text_of(params), id, ran.code, ran.message));
                }
            }
        }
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
            if (const std::optional<JSONValue> after = state(gateway); after != before) {
                fail(std::format("{}: {} was refused but changed the state ({})", id, what, before && after ? first_difference(*before, *after) : "no state"));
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
        const auto started = std::chrono::steady_clock::now();
        for (const JSONObject& example : examples) {
            ++m_examples;
            run_example(gateway, id, entry, example);
        }
        // What makes the contract slow
        if (const auto took = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count(); took > 5.0) {
            std::fprintf(stdout, "  slow: %s took %.1f s\n", id.c_str(), took);
        }
    }

    void run_example(Gateway& gateway, const std::string& id, const JSONObject& entry, const JSONObject& example)
    {
        // A command that shows something must make it visible: its tile hidden first, then shown and focused by it
        const std::string reveals = m_contract.consolidated ? std::string() : entry["ui_hints"]["reveals"].to_std_string();
        const bool hidden = !reveals.empty() && call(gateway, "ui.tiles.hide", JSONObject{{"tile", reveals}}).ok;
        const std::optional<JSONValue> before = state(gateway);
        const Outcome ran = call(gateway, id, example);
        if (!reveals.empty()) {
            check_revealed(gateway, id, example, reveals, hidden, ran.ok);
        }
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
            // Its first example that starts, once: what later examples need
            if (m_contract.complete.contains(id) && m_completed.insert(id).second) {
                complete_job(gateway, id, example);
            }
            return;
        }
        check_undo(gateway, id, example, before);
    }

    /**
     * A command that shows something (ui_hints "reveals"): after it succeeded its tile is in the layout and has the
     * focus (ui.inspect), also when it was hidden before; a refused command leaves the tile as it was, shown again here.
     */
    void check_revealed(Gateway& gateway, const std::string& id, const JSONObject& example, const std::string& tile, bool hidden, bool ran)
    {
        if (!ran) {
            if (hidden) {
                static_cast<void>(call(gateway, "ui.tiles.show", JSONObject{{"tile", tile}}));
            }
            return;
        }
        const Outcome inspected = call(gateway, "ui.inspect");
        if (!inspected.ok) {
            fail(std::format("{} {}: ui.inspect gives {} '{}'", id, text_of(example), inspected.code, inspected.message));
            return;
        }
        ++m_revealed;
        const JSONArray stillHidden = inspected.result["layout"]["layout"]["hidden"].to_array(JSONArray());
        const bool shown = std::ranges::none_of(stillHidden, [&tile](const JSONValue& item) { return item.to_std_string() == tile; });
        const std::string focused = inspected.result["focused"].to_std_string();
        if (!shown || focused != tile) {
            fail(std::format("{} {}: reports success but its tile {} is {} (focused: '{}'{})", id, text_of(example), tile, shown ? "shown" : "hidden", focused,
                             hidden ? ", hidden before" : ""));
        }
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
            fail(std::format("{} {}: edit.undo does not take it back ({})", id, text_of(example),
                             undone.ok ? (back ? first_difference((*before)["state"], (*back)["state"]) : "no state") : undone.message));
        }
        const Outcome redone = call(gateway, "edit.redo");
        const std::optional<JSONValue> again = state(gateway);
        if (!redone.ok || !again || (*again)["state"] != (*after)["state"]) {
            fail(std::format("{} {}: edit.redo does not make it again ({})", id, text_of(example),
                             redone.ok ? (again ? first_difference((*after)["state"], (*again)["state"]) : "no state") : redone.message));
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
        const Outcome ended = call(gateway, "app.job", JSONObject{{"job", job}, {"wait_s", job_wait()}});
        const std::string finished = ended.result["state"].to_std_string();
        if (!cancelled.ok && finished != "done" && finished != "failed") {
            fail(std::format("{}: app.cancel of its job gives {} '{}'", id, cancelled.code, cancelled.message));
        }
        if (finished == "cancelled") {
            ++m_cancelled;
            if (const std::optional<JSONValue> after = state(gateway); after != before) {
                fail(std::format("{}: its cancelled job changed the state ({})", id, before && after ? first_difference(*before, *after) : "no state"));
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
        const Outcome ended = call(gateway, "app.job", JSONObject{{"job", job}, {"wait_s", job_wait()}});
        if (ended.result["state"].to_string() != "done") {
            fail(std::format("{} {}: its job ends {} ({})", id, text_of(example), ended.result["state"].to_std_string(), shortened(text_of(ended.result))));
        }
    }

    Contract m_contract;
    TemporaryDirectory m_work{"mcp-contract"};
    std::map<std::string, JSONObject> m_registry;
    std::vector<std::string> m_failures;
    bool m_launched = false;
    std::set<std::string> m_completed;
    std::size_t m_menuEntries = 0;
    std::size_t m_sourceCommands = 0;
    std::size_t m_revealed = 0;
    std::size_t m_tools = 0;
    std::size_t m_menuRun = 0;
    std::size_t m_windowCommands = 0;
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
                 {"app.grant_agents", "what agents may do is the person's only (consent): refused to agents, see refused"},
                 {"app.revoke_agents", "what agents may do is the person's only (consent): refused to agents, see refused"},
                 {"app.agents", "what agents may do is the person's only (consent): refused to agents, see refused"}};
    // An agent can never grant, revoke or remember its own rights, also when it may act (D67)
    c.refused = {{"app.grant_agents", JSONObject{{"always", true}}, "forbidden"}, {"app.revoke_agents", JSONObject{{"always", true}}, "forbidden"}, {"app.agents", JSONObject{{"remember", true}}, "forbidden"}};
    // Undo and redo of what came before, then the session: the first example of app.save writes the file app.open reads
    c.last = {"edit.undo", "edit.redo", "app.save", "app.open"};
    c.failing = {{"ui.tiles.undock", "a headless window opens no windows of its own; test_viz_application undocks with a window host"},
                 {"ui.layout.float", "a headless window opens no windows of its own: floating the views needs the Qt or SDL host (no_window_support with its hint)"},
                 {"ui.tiles.dock", "docks only an undocked tile, which a headless window has none of"}};
    return c;
}

/**
 * Runs the examples of View > Zoom In, Zoom Out and Fit with a view of traces focused: the views that zoom by command
 * (the 3-D views zoom with the wheel).
 *
 * @param[in, out] c     The contract of a window with a view of traces.
 * @param[in]      tile  The tile of that view.
 */
void zoom_in_traces(Contract& c, const std::string& tile)
{
    for (const char* id : {"view.zoom_in", "view.zoom_out", "view.zoom_fit"}) {
        c.before[id].emplace_back("ui.tiles.show", JSONObject{{"tile", tile}});
    }
}

/**
 * States the error of View > Zoom In, Zoom Out and Fit in a window without a view of traces: not_zoomable, with the hint
 * to focus one.
 *
 * @param[in, out] c            The contract of the window.
 * @param[in]      application  The application's name.
 */
void zoom_without_traces(Contract& c, const std::string& application)
{
    for (const char* id : {"view.zoom_in", "view.zoom_out", "view.zoom_fit"}) {
        c.failing.emplace(id, application + " has no view of traces, the only views that zoom by command: not_zoomable, with the hint to focus one");
    }
}

/** @return The contract of MNE Browse. */
Contract browse_contract()
{
    Contract c = frame_contract("mne_browse", "mne_app_browse", "browse.info");
    c.sources = {"mne_browse"};
    const std::string sample = "MNE-sample-data/MEG/sample/";
    c.data = {sample + "sample_audvis_raw.fif", sample + "sample_audvis-ave.fif", sample + "sample_audvis_ecg-proj.fif"};
    c.files = {{"sample_audvis_raw.fif", sample + "sample_audvis_raw.fif"},
               {"sample_audvis-ave.fif", sample + "sample_audvis-ave.fif"},
               {"sample_audvis_ecg-proj.fif", sample + "sample_audvis_ecg-proj.fif"}};
    // The recording, then what the loading examples read: the files the saving examples write
    c.first = {"browse.open", "browse.annotations.add", "browse.annotations.save", "browse.bads.save", "browse.events.save", "browse.average", "browse.covariance.raw"};
    c.last.insert(c.last.end(), {"browse.sample.open", "browse.close"});
    c.failing.insert({{"browse.ubm.extract", "the example's synthetic clock and local test encoder do not match the sample recording; test_browse_ubm_search checks extraction and ranking"},
                      {"app.job", "MNE Browse runs no jobs: every command ends before it answers; app.job is checked on the jobs of MNE Analyze"},
                      {"app.cancel", "MNE Browse runs no job 1 to cancel; app.cancel is checked on the jobs of MNE Analyze"}});
    c.effectful = "browse.step";
    c.effectful_params = JSONObject{{"step", "filter"}};
    // The measure tool reads one channel: the traces leave the butterfly mode an earlier example turned on
    c.before = {{"ui.tool.apply", {{"browse.display", JSONObject{{"butterfly", false}}}}}};
    return c;
}

/** @return The contract of MNE Anonymize. */
Contract anonymize_contract()
{
    Contract c = frame_contract("mne_anonymize_gui", "mne_app_anonymize_gui", "anonymize.status");
    c.sources = {"mne_anonymize"};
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
    zoom_without_traces(c, "MNE Anonymize");
    return c;
}

/**
 * @return The files the examples of MNE Analyze and MNE Inspect name in the copy of MNE-sample-data, and where they are
 *         copied from (relative to resources/data). The raw recording is the sample recording cut to its first minute
 *         (mne-cpp-test-data, as MNE-Python's testing data): the contract checks the commands, not their numbers (the
 *         scenarios of mne-analyze do, on the whole recording), and its preprocessing jobs take a tenth of the time.
 */
std::map<std::string, std::string> analyze_files()
{
    std::map<std::string, std::string> files{{"MNE-sample-data/MEG/sample/sample_audvis_raw.fif", "mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif"}};
    for (const char* file : {"MEG/sample/sample_audvis-ave.fif",
                             "MEG/sample/sample_audvis-meg-oct-6-meg-inv.fif",
                             "MEG/sample/sample_audvis_raw-trans.fif",
                             "MEG/sample/sample_audvis_set1.dip",
                             "MEG/sample/sample_audvis-cov.fif",
                             "MEG/sample/ernoise_raw.fif",
                             "SSS/ct_sparse_mgh.fif",
                             "SSS/sss_cal_mgh.dat",
                             "subjects/sample/bem/sample-head.fif",
                             "subjects/sample/bem/sample-oct-6-src.fif",
                             "subjects/sample/bem/sample-5120-bem.fif",
                             "subjects/sample/bem/sample-5120-bem-sol.fif",
                             "subjects/sample/bem/inner_skull.surf",
                             "subjects/sample/bem/outer_skull.surf",
                             "subjects/sample/bem/outer_skin.surf",
                             "subjects/sample/mri/T1.mgz",
                             "subjects/sample/mri/transforms/talairach.xfm",
                             "subjects/sample/label/lh.aparc.annot",
                             "subjects/sample/label/rh.aparc.annot",
                             "subjects/sample/label/lh.aparc.a2009s.annot",
                             "subjects/sample/label/rh.aparc.a2009s.annot",
                             "subjects/sample/surf/lh.seghead"}) {
        files.emplace(std::format("MNE-sample-data/{}", file), std::format("MNE-sample-data/{}", file));
    }
    for (const char* hemi : {"lh", "rh"}) {
        for (const char* surface : {"white", "inflated", "pial", "orig", "sphere", "sphere.reg", "curv", "sulc"}) {
            const std::string file = std::format("MNE-sample-data/subjects/sample/surf/{}.{}", hemi, surface);
            files.emplace(file, file);
        }
    }
    return files;
}

/** @return The contract of MNE Analyze. */
Contract analyze_contract()
{
    Contract c = frame_contract("mne_analyze", "mne_app_analyze", "analyze.status");
    c.sources = {"mne_analyze"};
    // A copy of the parts of the sample data the examples name: the examples name them relative to MNE-sample-data, and
    // what the commands write next to their input lands in the copy
    for (const auto& [file, source] : analyze_files()) {
        c.data.push_back(source);
        c.files.emplace(file, source);
    }
    c.folder = "MNE-sample-data";
    c.environment = {{"MNE_DATASETS_SAMPLE_PATH", "${work}"}};
    // Navigation (undo takes changes back, not which step is shown) and the time of a playing estimate
    c.ignored = {"busy", "step", "/view/time"};
    c.files.emplace("MNE-sample-data/subjects/sample/mri/orig.mgz", "MNE-sample-data/subjects/sample/mri/orig.mgz");
    c.files.emplace("MNE-sample-data/MEG/sample/sample_audvis-meg-lh.stc", "MNE-sample-data/MEG/sample/sample_audvis-meg-lh.stc");
    c.files.emplace("MNE-sample-data/MEG/sample/sample_audvis-meg-rh.stc", "MNE-sample-data/MEG/sample/sample_audvis-meg-rh.stc");
    // The MRI fiducials estimated and saved where mne coreg keeps them, which the examples of analyze.coreg.fiducials read
    c.setup = {{"analyze.sample.open", JSONObject()},
               {"analyze.coreg.fiducials", JSONObject{{"source", "estimated"}}},
               {"analyze.coreg.fiducials.save", JSONObject{{"file", "subjects/sample/bem/sample-fiducials.fif"}, {"overwrite", true}}},
               {"analyze.project.write", JSONObject{{"file", "session.mna"}}}};
    // The sample data with the raw recording and an estimate file, the subject, the estimate and its labels; the anatomy
    // and the forward model, the covariance and the inverse operator made (their jobs run to the end); then the rest
    c.first = {"analyze.file.open", "analyze.subject.open", "analyze.file.subject",
               "analyze.results.apply_inverse", "analyze.labels.list", "analyze.labels.time_courses", "analyze.connectivity.compute",
               "analyze.anatomy.source_space", "analyze.anatomy.bem_model", "analyze.anatomy.bem_solution", "analyze.forward.compute",
               "analyze.covariance.compute", "analyze.inverse.make", "analyze.dipoles.load",
               "analyze.dipoles.fit", "analyze.dipoles.keep"};
    c.complete = {"analyze.anatomy.source_space", "analyze.anatomy.bem_model", "analyze.anatomy.bem_solution", "analyze.forward.compute",
                  "analyze.evoked.average", "analyze.covariance.compute", "analyze.inverse.make", "analyze.dipoles.fit"};
    // The kept dipoles forgotten once they are refitted, an average of its own, the file closed and the sample data
    // opened again (which closes every file) at the end: the examples name the files the setup and analyze.file.open
    // open (f1 to f8)
    c.last.insert(c.last.begin(), {"analyze.dipoles.forget", "analyze.evoked.average", "analyze.file.close", "analyze.sample.open"});
    c.failing.insert({{"analyze.history.branch", "the example needs an open preprocessing result; test_analyze_headless_preprocess runs a two-step branch"},
                      {"analyze.history.compare", "the example needs two processed averages of one recording; test_analyze_window compares 100 and 200 Hz branches"},
                      {"analyze.history.recompute", "these IDs do not form a shared recording branch; test_analyze_headless_preprocess runs the complete graph through dSPM"},
                      {"analyze.history.export", "the example requires a processed recording, not the sample transform; test_analyze_headless_preprocess exports recording branches"},
                      {"analyze.history.replay", "no recording script is staged in this contract; test_analyze_headless_preprocess verifies replay after closing the original result"},
                      {"analyze.batch.run", "requires a BIDS dataset and saved recipe; the transfer-recipe workflow runs and resumes both recordings"},
                      {"analyze.recipe.save", "saving requires a processed result; test_analyze_headless_preprocess saves a resampling recipe"},
                      {"analyze.recipe.apply", "no recipe is staged here; test_analyze_headless_preprocess verifies rebinding to another input"},
                      {"analyze.decode.ssvep", "the example requires an aligned EEG window; the offline-decoding workflow supplies one"},
                      {"analyze.decode.speech_envelope", "the example requires aligned training and test data; the offline-decoding workflow supplies both"},
                      {"analyze.decode.image_retrieval", "the example needs image IDs and aligned scores; the offline-decoding workflow supplies both"},
                      {"analyze.ubm.decode", "the example requires a separately obtained ONNX encoder; no UBM weights ship in the test installation"},
                      {"analyze.anatomy.recon_all", "needs FreeSurfer, which the test machines have not (FREESURFER_HOME); test_analyze_headless runs it with a stand-in"},
                      {"analyze.anatomy.watershed", "needs FreeSurfer's mri_watershed, which the test machines have not; test_analyze_headless runs it with a stand-in"},
                      {"analyze.morph.compute", "needs fsaverage, which the contract does not copy (300 MB); the scenario mne-analyze/cookbook-auditory morphs"},
                      {"analyze.morph.show", "shows a morph, which needs fsaverage (see analyze.morph.compute)"},
                      {"ui.sidebar.toggle", "the Results step, where the examples leave MNE Analyze, shows no side panel"},
                      {"app.cancel", "job 1 has ended when the example runs; the contract cancels every job of MNE Analyze by its id"},
                      {"app.job", "job 1 is out of the list of recent jobs when the example runs; the contract reads every job of MNE Analyze by its id"}});
    c.effectful = "analyze.view.surface";
    c.effectful_params = JSONObject{{"surface", "pial"}};
    // The raw recording analyze.file.open opened, in its view of traces
    zoom_in_traces(c, "raw");
    return c;
}

/** @return The contract of MNE Inspect: MNE Analyze's viewer without what writes or analyses, and the library of a BIDS dataset. */
Contract inspect_contract()
{
    Contract c = frame_contract("mne_inspect", "mne_app_inspect", "analyze.status");
    c.sources = {"mne_inspect"};
    for (const auto& [file, source] : analyze_files()) {
        c.data.push_back(source);
        c.files.emplace(file, source);
    }
    c.files.emplace("MNE-sample-data/MEG/sample/sample_audvis-meg-lh.stc", "MNE-sample-data/MEG/sample/sample_audvis-meg-lh.stc");
    c.files.emplace("MNE-sample-data/MEG/sample/sample_audvis-meg-rh.stc", "MNE-sample-data/MEG/sample/sample_audvis-meg-rh.stc");
    // A BIDS dataset of two subjects for the library, as the examples name it
    const std::string trunc = "mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
    c.data.push_back(trunc);
    for (const char* subject : {"01", "02"}) {
        c.files.emplace(std::format("MNE-sample-data/ds000248/sub-{0}/meg/sub-{0}_task-rest_meg.fif", subject), trunc);
    }
    c.texts.emplace("MNE-sample-data/ds000248/dataset_description.json", R"({"Name": "MNE sample data", "BIDSVersion": "1.9.0"})");
    c.folder = "MNE-sample-data";
    c.environment = {{"MNE_DATASETS_SAMPLE_PATH", "${work}"}};
    c.ignored = {"busy", "step", "/view/time"};
    // The files the examples name by id: the evoked responses, the inverse operator, the transform and the head
    // (f1 to f4); analyze.file.open then opens the raw data (f5) and the estimate (f6, f7)
    c.setup = {{"analyze.file.open", JSONObject{{"file", "MEG/sample/sample_audvis-ave.fif"}}},
               {"analyze.file.open", JSONObject{{"file", "MEG/sample/sample_audvis-meg-oct-6-meg-inv.fif"}}},
               {"analyze.file.open", JSONObject{{"file", "MEG/sample/sample_audvis_raw-trans.fif"}}},
               {"analyze.file.open", JSONObject{{"file", "subjects/sample/bem/sample-head.fif"}}}};
    c.first = {"analyze.file.open", "analyze.subject.open", "analyze.file.subject", "analyze.labels.list", "inspect.library.open", "inspect.library.list",
               "analyze.dipoles.load", "analyze.dipoles.keep"};
    c.last.insert(c.last.begin(), {"analyze.dipoles.forget", "inspect.library.close", "analyze.file.close"});
    c.failing = {{"ui.tiles.undock", "a headless window opens no windows of its own; test_viz_application undocks with a window host"},
                 {"ui.layout.float", "a headless window opens no windows of its own: floating the views needs the Qt or SDL host (no_window_support with its hint)"},
                 {"ui.tiles.dock", "docks only an undocked tile, which a headless window has none of"},
                 {"analyze.file.open", "its last example opens session.mna, an MNA project, which MNE Inspect does not write (MNE Analyze's analyze.project.write does)"},
                 {"app.job", "MNE Inspect runs no jobs: it analyses nothing"},
                 {"app.cancel", "MNE Inspect runs no job 1 to cancel"},
                 {"app.open", "MNE Inspect saves no session (app.save writes and is withheld); it opens one MNE Analyze saved"}};
    c.effectful = "analyze.view.surface";
    c.effectful_params = JSONObject{{"surface", "pial"}};
    // The raw data analyze.file.open opened, in its view of traces
    zoom_in_traces(c, "raw");
    return c;
}

/** @return The contract of MNE Digitize. */
Contract digitize_contract()
{
    Contract c = frame_contract("mne_digitize", "mne_app_digitize", "digitize.status");
    c.sources = {"mne_digitize"};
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
    zoom_without_traces(c, "MNE Digitize");
    return c;
}

/**
 * @return The contract of MNE Scan: its acquisition service started as its operator would, with the operator's grant
 *         for the session (--grant-agents); every command through mne_command of mne_mcp.
 */
Contract scan_contract()
{
    Contract c;
    c.application = "mne_scan";
    c.executable = "mne_scan";
    c.tool = "mne_command";
    c.consolidated = true;
    c.state = "scan.status";
    c.sources = {"mne_scan"};
    c.internal = {{"control.registry", "a method of the control channel with which the window reads the service's registry, no command"},
                  {"control.remember", "a method of the control channel with which the operator's window remembers the grant of agents, which agents never may"},
                  {"toast.action.service", "the button of the toast that connects the window to its service again: the window's own link, which the service cannot run"}};
    c.registry_arguments = {"--headless", "--window", "--registry-json", "${work}/registry.json"};
    c.registry_file = "registry.json";
    c.user = {"--headless", "--control"};
    c.grant = {};
    // The operator's recording folder, below which agents write their recordings, projects and digitizations (D67)
    c.service = {"--headless", "--control", "--grant-agents", "--window", "--output", "${work}"};
    const std::string sample = "MNE-sample-data/";
    c.data = {sample + "MEG/sample/sample_audvis_raw.fif", sample + "MEG/sample/sample_audvis_raw-trans.fif", sample + "subjects/sample/bem/sample-head.fif"};
    c.files = {{"sample_audvis_raw.fif", sample + "MEG/sample/sample_audvis_raw.fif"},
               {"sample_audvis_raw-trans.fif", sample + "MEG/sample/sample_audvis_raw-trans.fif"},
               {"sample-head.fif", sample + "subjects/sample/bem/sample-head.fif"},
               {"resources/mne_scan/setups/mna_scan_auditory.mna", "../mne_scan/setups/mna_scan_auditory.mna"}};
    // What agents may do is the operator's decision, whatever the grant (D67)
    c.refused = {{"control.grant", JSONObject{{"always", true}}, "forbidden"},
                 {"recording.folder.set", JSONObject{{"folder", "/data/elsewhere"}}, "forbidden"},
                 {"stimulation.confirm", JSONObject{{"max_rate_hz", 100}, {"max_duration_s", 100}, {"max_intensity", 100}}, "forbidden"},
                 {"stimulation.reject", JSONObject(), "forbidden"}};
    // The simulated digitizer with points taken and saved; the auditory setup loaded and started, recorded and stopped
    // What changes on its own while the setup runs
    c.ignored = {"buffers", "latency", "run", "last_event", "/recording/elapsed", "/recording/bytes", "/recording/free_bytes", "/recording/samples",
                 "/recording/annotations", "/agents/disk"};
    // The simulated digitizer with points taken and saved; devices opened and closed while nothing runs; the auditory
    // setup loaded, saved, started and recorded; the rest while it runs, the window in its Record step; stopped at the end
    c.first = {"digitize.connect", "digitize.montage", "digitize.hpi_coils", "digitize.take", "digitize.save", "digitize.save_bids", "digitize.verify", "digitize.skip",
               "device.open", "device.impedances", "device.list", "device.close", "setup.list", "setup.load", "setup.save", "scan.start", "recording.start",
               "marker.add", "recording.pause", "recording.resume", "observe.result"};
    c.before = {{"ui.commands", {{"ui.invoke", JSONObject{{"command", "step.record"}}}}}};
    c.last = {"digitize.remove", "digitize.clear", "digitize.disconnect", "recording.stop", "scan.stop"};
    c.skipped = {{"scan.quit", "ends the service; the contract ends it itself"},
                 {"recording.folder.set", "the operator's decision (consent): refused to agents, see refused"},
                 {"stimulation.confirm", "the operator's decision (consent): refused to agents, see refused"},
                 {"stimulation.reject", "the operator's decision (consent): refused to agents, see refused"}};
    c.failing = {{"digitize.connect", "its second example is a Polhemus Fastrak on a serial port, which the test machine has not; the first, the simulated digitizer, connects"},
                 {"ui.tiles.undock", "a headless window opens no windows of its own; test_viz_application undocks with a window host"},
                 {"ui.layout.float", "a headless window opens no windows of its own: floating the views needs the Qt or SDL host (no_window_support with its hint)"},
                 {"ui.tiles.dock", "docks only an undocked tile, which a headless window has none of"},
                 {"ui.drop", "MNE Scan takes no dropped files; the error tells to load a setup (setup.load)"},
                 {"ui.sidebar.toggle", "the Record step shows no side panel; MNE Browse and MNE Analyze toggle theirs"},
                 {"ui.tool.apply", "the example's cursors at 40.1 and 40.2 s lie beyond the samples the replay holds when it runs (tool_failed with its hint); MNE Browse measures them on its recording"},
                 {"stream.source_space", "its example names the inverse node of scan_sample_inverse.mna; the auditory setup the contract runs has none"},
                 {"device.impedances", "its test current stimulates: an agent measures with a protocol the operator confirmed, which the contract's agent cannot; test_scan_agents measures with one"},
                 {"stimulation.start", "runs only a protocol the operator confirmed, which the contract's agent cannot; test_scan_agents runs it"},
                 {"stimulation.stop", "stops a running stimulation, which the contract's agent cannot start; test_scan_agents stops one"}};
    c.effectful = "scan.start";
    return c;
}

/** @return The components of a channel of MNE Launcher at @p version; MNE Analyze's program is this test, which ends at once. */
std::vector<mne::test::FakeComponent> launcher_components(const std::string& version, const std::string& program)
{
    using mne::test::FakeComponent;
    const std::string self(kSelf);
    // A component names its executables without the .exe that Windows adds to their files
    const std::string executable = std::filesystem::path(self).stem().string();
    return {FakeComponent{.id = "runtime", .version = version, .kind = "runtime", .files = {{"lib/libfake.so", "library " + version}}, .exports = {"lib"}},
            FakeComponent{.id = "tools",
                          .version = version,
                          .kind = "tool",
                          .files = {{"bin/mne_fake_tool", "tool " + version}},
                          .dependencies = {{"runtime", version}},
                          .executables = {"mne_fake_tool"},
                          .suite = true},
            FakeComponent{.id = "mne_analyze",
                          .version = version,
                          .kind = "application",
                          .files = {{"bin/" + self, program}},
                          .dependencies = {{"runtime", version}},
                          .executables = {executable}},
            FakeComponent{.id = "mne_scan",
                          .version = version,
                          .kind = "application",
                          .files = {{"bin/" + self, program}},
                          .dependencies = {{"runtime", version}},
                          .executables = {executable}},
            FakeComponent{.id = "sample-data", .version = version, .kind = "data", .files = {{"README.txt", "sample data " + version}}}};
}

/** @return The contract of MNE Launcher: signed channels in the working folder, everything installed under it (MNE_LAUNCHER_ROOT). */
Contract launcher_contract()
{
    Contract c = frame_contract("mne_launcher_gui", "mne_app_launcher", "launcher.list");
    c.application = "mne_launcher";
    c.sources = {"mne_launcher"};
    // The stable channel at 1.0.0 and the beta channel with the updates at 2.0.0, signed with a key of the test
    c.prepare = [](const std::filesystem::path& work, JSONObject& policy) {
#if defined(_WIN32)
        // A copy of this test, which ends at once (kChildVariable) and finds its libraries on the PATH
        const Expected<std::vector<std::byte>> bytes = read_file_bytes(executable_dir() / kSelf);
        if (!bytes) {
            return false;
        }
        const std::string program(reinterpret_cast<const char*>(bytes->data()), bytes->size()); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): bytes
        set_environment(kChildVariable, "1");
#else
        // A script that ends at once: a copy of this test would not find its libraries where it is installed
        const std::string program = "#!/bin/sh\nexit 0\n";
#endif
        const Ed25519Seed seed = mne::test::make_test_key();
        static_cast<void>(mne::test::publish(work / "channels" / "stable", launcher_components("1.0.0", program), 1, seed, "stable"));
        static_cast<void>(mne::test::publish(work / "channels" / "beta", launcher_components("2.0.0", program), 2, seed, "beta"));
        policy.insert("launcher", JSONObject{{"manifest_url", utf8_from_path(work / "channels") + "/{channel}/manifest.json"}, {"trusted_keys", JSONArray{to_hex(ed25519_public_key(seed))}}});
        return true;
    };
    c.environment = {{"MNE_LAUNCHER_ROOT", "${work}/MNE-CPP"}};
    // A cancelled update keeps what it downloaded for the next one (the download resumes)
    c.ignored = {"update_downloaded"};
    // MNE Analyze, MNE Scan and the sample data installed: what launcher.open, launcher.update, launcher.rollback and
    // launcher.remove name; the example of launcher.install that waits for MNE Scan may answer before it is installed on
    // a loaded machine, and then its job is cancelled
    c.setup = {{"launcher.install", JSONObject{{"components", JSONArray{"mne_analyze", "sample-data", "mne_scan"}}}}};
    // Installed from the stable channel, then the beta channel with its updates, MNE Scan taken back and the sample data removed
    c.first = {"launcher.install", "launcher.open", "launcher.repair", "launcher.channel", "launcher.update", "launcher.update_all", "launcher.rollback", "launcher.remove"};
    c.complete = {"launcher.install", "launcher.update", "launcher.rollback"};
    // Enabled with its background process started, then disabled, which ends it
    c.last.insert(c.last.begin(), {"launcher.background.enable", "launcher.background.disable"});
    c.failing.insert({{"app.cancel", "job 1, the setup's install, has ended when the example runs; the contract cancels every job of MNE Launcher by its id"},
                      {"ui.sidebar.toggle", "MNE Launcher has no side panel (no rail); MNE Browse and MNE Analyze toggle theirs"},
                      {"ui.drop", "MNE Launcher takes no dropped files (it installs components, it opens no files); the error tells to use the application's open command"}});
    c.effectful = "launcher.channel";
    c.effectful_params = JSONObject{{"value", "beta"}};
    zoom_without_traces(c, "MNE Launcher");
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
    void analyze();
    void anonymize();
    void browse();
    void digitize();
    void inspect();
    void launcher();
    void scan();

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

void TestMcpContract::analyze()
{
    check(analyze_contract());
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

void TestMcpContract::inspect()
{
    check(inspect_contract());
}

//=============================================================================================================

void TestMcpContract::launcher()
{
    check(launcher_contract());
}

//=============================================================================================================

void TestMcpContract::scan()
{
    check(scan_contract());
}

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    if (std::getenv(kChildVariable) != nullptr) { // NOLINT(concurrency-mt-unsafe): before any thread
        // An application MNE Launcher opens: it ends at once
        return 0;
    }
    mne::test::let_children_find_the_libraries();
    using MneTestSuite = TestMcpContract;
    return mne::test::run<TestMcpContract>("TestMcpContract",
                                           {MNE_TEST(analyze), MNE_TEST(anonymize), MNE_TEST(browse), MNE_TEST(digitize), MNE_TEST(inspect), MNE_TEST(launcher), MNE_TEST(scan)}, argc, argv);
}
