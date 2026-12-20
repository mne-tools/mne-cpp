//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    mne_mcp, the MCP gateway (`mne mcp`): serves the MNE-CPP applications and command-line tools to agents
 *           over stdio.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "applications.h"
#include "cli_tools.h"
#include "instance_hub.h"
#include "mcp_server.h"
#include "tool_catalog.h"
#include <mne/base/base.h>
#include <mne/engine/engine.h>
#include <mne/engine/mcp_clients.h>
#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <csignal>
#include <cstdio>
#include <exception>
#include <algorithm>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mcpgateway;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr const char* kName = "mne_mcp";
constexpr int kExitFailed = 1;
constexpr int kExitUsage = 2;

#if defined(_WIN32)
constexpr const char* kScanExecutable = "mne_scan.exe";
constexpr const char* kGatewayExecutable = "mne_mcp.exe";
#else
constexpr const char* kScanExecutable = "mne_scan";
constexpr const char* kGatewayExecutable = "mne_mcp";
#endif

/** Writes a usage error for people and returns its exit code. */
int usage_error(const std::string& message)
{
    std::fputs(std::format("{}: error (usage): {}\n{} --help lists the options.\n", kName, message, kName).c_str(), stderr);
    return kExitUsage;
}

/** The clients named by --add-to or --remove-from ("all": every client whose configuration folder exists). */
std::expected<std::vector<McpClient>, std::string> named_clients(const std::vector<std::string>& names, const McpClientHome& home)
{
    std::vector<McpClient> clients;
    for (const std::string& name : names) {
        if (name == "all") {
            for (const McpClient client : mcp_clients()) {
                if (mcp_client_state(client, home).detected && std::ranges::find(clients, client) == clients.end()) {
                    clients.push_back(client);
                }
            }
            continue;
        }
        const std::optional<McpClient> client = parse_mcp_client(name);
        if (!client) {
            return std::unexpected(std::format("unknown MCP client '{}'", name));
        }
        if (std::ranges::find(clients, *client) == clients.end()) {
            clients.push_back(*client);
        }
    }
    return clients;
}

/**
 * --clients, --add-to, --remove-from and --agents: the server "mne" in the configuration files of MCP clients and the
 * agent consent switch. Writes a JSON report to standard output.
 */
int configure_clients(const CommandLineParser& parser, const McpServerCommand& command)
{
    const McpClientHome home = McpClientHome::detect();
    const std::filesystem::path settings = user_settings_file();
    const std::vector<std::filesystem::path> policies = policy_files();
    const bool dryRun = parser.is_set("dry-run");
    JSONArray changes;
    JSONArray errors;
    const auto report_error = [&errors](std::string_view client, const std::string& message, std::string_view hint) {
        errors.append(JSONObject{{"client", std::string(client)}, {"message", message}, {"hint", std::string(hint)}});
    };
    const auto remove_from = [&](const std::vector<McpClient>& clients) {
        for (const McpClient client : clients) {
            if (const auto removed = remove_mcp_client_entry(client, home, dryRun); removed) {
                changes.append(removed->to_json());
            } else {
                report_error(mcp_client_id(client), removed.error().what(), "Remove the server \"mne\" from the file by hand.");
            }
        }
    };

    if (parser.is_set("agents")) {
        const std::string choice = parser.value("agents");
        if (choice != "allow" && choice != "refuse") {
            return usage_error("--agents takes allow or refuse");
        }
        if (!dryRun) {
            if (auto written = write_agent_consent(choice == "allow", settings, policies); !written) {
                report_error("", written.error().what(), "An administrator changes it in the policy file (policy.json).");
            }
        }
        if (choice == "refuse") {
            // Refusing agents takes the entries MNE-CPP wrote out of every client again
            remove_from(std::vector<McpClient>(mcp_clients().begin(), mcp_clients().end()));
        }
    }
    const AgentConsent consent = read_agent_consent(settings, policies);

    if (parser.is_set("remove-from")) {
        const auto clients = named_clients(parser.values("remove-from"), home);
        if (!clients) {
            return usage_error(clients.error() + " (one of claude-desktop, claude-code, vscode, cursor, lmstudio, all)");
        }
        remove_from(*clients);
    }
    if (parser.is_set("add-to")) {
        const auto clients = named_clients(parser.values("add-to"), home);
        if (!clients) {
            return usage_error(clients.error() + " (one of claude-desktop, claude-code, vscode, cursor, lmstudio, all)");
        }
        for (const McpClient client : *clients) {
            if (consent.refused()) {
                report_error(mcp_client_id(client), "AI agents may not use MNE-CPP on this computer, so no client gets the server \"mne\"",
                             consent.managed ? "The administrator's policy file decides it." : "Allow them first: mne_mcp --agents allow.");
                continue;
            }
            if (const auto added = add_mcp_client_entry(client, home, command, dryRun); added) {
                changes.append(added->to_json());
            } else {
                report_error(mcp_client_id(client), added.error().what(),
                             std::format("Paste this into the file by hand: {}", JSONDocument(mcp_client_snippet(client, command)).to_json()));
            }
        }
    }

    JSONObject result{{"dry_run", dryRun}, {"agents", consent.to_json()}, {"changes", changes}, {"errors", errors}};
    if (parser.is_set("clients")) {
        JSONArray states;
        for (const McpClient client : mcp_clients()) {
            states.append(mcp_client_state(client, home).to_json());
        }
        result.insert("clients", states);
    }
    std::fputs((JSONDocument(result).to_json() + "\n").c_str(), stdout);
    for (const JSONValue& error : errors) {
        std::fputs(std::format("{}: {}{}\n", kName, error["message"].to_string(), error["hint"].to_string().empty() ? std::string() : " " + error["hint"].to_std_string()).c_str(),
                   stderr);
    }
    return errors.empty() ? 0 : kExitFailed;
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser(
        "The MCP gateway of MNE-CPP (`mne mcp`): an MCP server on standard input and output that reaches every running "
        "MNE-CPP application with a control channel (MNE Scan's acquisition service: mne_scan --headless --control) "
        "through its instance file, the applications on the shared frame before they run (it starts them headless on "
        "demand) and the command-line tools next to it, with tools generated from the applications' command registries "
        "and the tools' --describe-json. Agents observe only until the operator grants them to act in an application; "
        "command-line tools read within the read roots and write only within the write roots.\n\n"
        "Configure it in an MCP client as the command `mne_mcp` (with --write-root <folder> to let agents write), or let "
        "it write itself into a client: --add-to <client> (claude-desktop, claude-code, vscode, cursor, lmstudio or all; "
        "with --dry-run to see the change first) keeps every other entry of the client's file and a copy of the original; "
        "the --read-root and --write-root given with it become the entry's arguments. It does not serve when AI agents "
        "were refused (--agents refuse, or agents.allowed = false in the administrator's policy file). Exit codes: 0 when "
        "standard input closes or the clients were configured, 1 when agents are refused or a client's file could not "
        "be changed, 2 on a usage error.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"name"}, "Name this client shows in the applications (default \"mne mcp\").", "text", "mne mcp"});
    parser.add_option({{"scan"}, "The mne_scan executable that mne_instances launch starts (default: next to mne_mcp).", "file", "", CommandLineValueInfo::input_file()});
    parser.add_option({{"poll"}, "Milliseconds between two looks for applications (default 500).", "ms", "500", CommandLineValueInfo::integer(10)});
    parser.add_option({{"timeout"}, "Seconds to wait for an application's reply (default 30).", "s", "30", CommandLineValueInfo::number(0)});
    parser.add_option({{"list-tools"}, "Write the tools (as tools/list returns them) as JSON to standard output and exit.", "", ""});
    parser.add_option({{"no-cache"}, "Neither read nor write the registries and descriptions remembered in <settings>/mcp.", "", ""});
    parser.add_option({{"tools-dir"}, "Folder of the command-line tools offered as mne_tool_* (default: the folder of mne_mcp).", "dir", "", CommandLineValueInfo::input_file()});
    parser.add_option({{"no-tools"}, "Offer none of the command-line tools of --tools-dir.", "", ""});
    parser.add_option({{"tool"}, "A single command-line tool to offer as well; may be repeated.", "file", "", CommandLineValueInfo{.type = CommandLineType::Path, .path = CommandLinePathRole::Input, .repeatable = true}});
    parser.add_option({{"manifest"}, "The applications and tools of the gateway (default: mne_mcp.json next to mne_mcp).", "file", "", CommandLineValueInfo::input_file()});
    parser.add_option({{"apps-dir"}, "Folder of the applications of the manifest; may be repeated (default: the folder of mne_mcp).", "dir", "", CommandLineValueInfo{.type = CommandLineType::Path, .path = CommandLinePathRole::Input, .repeatable = true}});
    parser.add_option({{"no-apps"}, "Neither describe nor start the applications of the manifest.", "", ""});
    parser.add_option({{"read-root"}, "Folder whose files command-line tools may read; may be repeated (default: the working folder).", "dir", "", CommandLineValueInfo{.type = CommandLineType::Path, .path = CommandLinePathRole::Input, .repeatable = true}});
    parser.add_option({{"write-root"}, "Folder command-line tools may write in; may be repeated. Without one no tool that writes runs.", "dir", "", CommandLineValueInfo{.type = CommandLineType::Path, .path = CommandLinePathRole::Input, .repeatable = true}});
    parser.add_option({{"idle"}, "Seconds after which an idle application the gateway started is stopped (default 600).", "s", "600", CommandLineValueInfo::number(0)});
    parser.add_option({{"tool-timeout"}, "Seconds a command-line tool may run (default 3600).", "s", "3600", CommandLineValueInfo::number(0)});
    parser.add_option({{"log"}, "Append one JSON line per tool call to this file: the tool, its arguments, the seconds it took and its result or its error (code, message, hint).", "file", "", CommandLineValueInfo::output_file()});
    parser.add_option({{"clients"}, "Write the MCP clients (their configuration files and whether they have the server \"mne\") and the agent consent as JSON and exit.", "", ""});
    CommandLineValueInfo clientNames = CommandLineValueInfo::one_of({"claude-desktop", "claude-code", "vscode", "cursor", "lmstudio", "all"});
    clientNames.repeatable = true;
    parser.add_option({{"add-to"}, "Write the server \"mne\" (this mne_mcp) into the configuration file of an MCP client and exit; may be repeated.", "client", "", clientNames});
    parser.add_option({{"remove-from"}, "Remove the server \"mne\" of MNE-CPP from the configuration file of an MCP client and exit; may be repeated.", "client", "", clientNames});
    parser.add_option({{"agents"}, "Allow or refuse AI agents the use of MNE-CPP (the consent switch of settings.json; refuse also removes the server from every client) and exit.", "allow|refuse", "", CommandLineValueInfo::one_of({"allow", "refuse"})});
    parser.add_option({{"dry-run"}, "With --add-to, --remove-from or --agents: report what would change and write nothing.", "", ""});
    parser.set_effects({"observe", "configure", "acquire", "record", "write_file"});
    if (!parser.parse(argc, argv)) {
        return usage_error(parser.error_text());
    }
    if (parser.describe_requested()) {
        std::fputs((JSONDocument(parser.describe_json(kName, MNE_CPP_VERSION)).to_json() + "\n").c_str(), stdout);
        return 0;
    }
    if (parser.is_set("help")) {
        std::fputs(parser.help_text(kName).c_str(), stdout);
        return 0;
    }
    if (parser.is_set("version")) {
        std::fputs(std::format("{} {}\n", kName, MNE_CPP_VERSION).c_str(), stdout);
        return 0;
    }
    if (!parser.positional_arguments().empty()) {
        return usage_error(std::format("unexpected argument '{}'", parser.positional_arguments().front()));
    }
    int poll = 0;
    double timeout = 0.0;
    double idle = 0.0;
    double toolTimeout = 0.0;
    try {
        poll = std::stoi(parser.value("poll"));
        timeout = std::stod(parser.value("timeout"));
        idle = std::stod(parser.value("idle"));
        toolTimeout = std::stod(parser.value("tool-timeout"));
    } catch (const std::exception&) {
        return usage_error("--poll, --timeout, --idle and --tool-timeout take numbers");
    }
    if (poll < 10 || timeout <= 0.0 || idle <= 0.0 || toolTimeout <= 0.0) {
        return usage_error("--poll must be at least 10 ms, --timeout, --idle and --tool-timeout positive");
    }
    const auto milliseconds = [](double seconds) {
        return std::chrono::milliseconds(static_cast<std::int64_t>(seconds * 1000.0));
    };
    std::error_code error;
    std::vector<std::filesystem::path> readRoots;
    std::vector<std::filesystem::path> writeRoots;
    for (const std::string& root : parser.values("read-root")) {
        readRoots.push_back(std::filesystem::absolute(path_from_utf8(root), error));
    }
    for (const std::string& root : parser.values("write-root")) {
        writeRoots.push_back(std::filesystem::absolute(path_from_utf8(root), error));
    }
    for (const std::filesystem::path& root : writeRoots) {
        if (!std::filesystem::is_directory(root, error)) {
            return usage_error(std::format("--write-root '{}' is no folder", root.string()));
        }
    }
    if (parser.is_set("clients") || parser.is_set("add-to") || parser.is_set("remove-from") || parser.is_set("agents")) {
        McpServerCommand command{.command = utf8_from_path(executable_dir() / kGatewayExecutable), .args = {}};
        for (const std::filesystem::path& root : readRoots) {
            command.args.insert(command.args.end(), {"--read-root", utf8_from_path(root)});
        }
        for (const std::filesystem::path& root : writeRoots) {
            command.args.insert(command.args.end(), {"--write-root", utf8_from_path(root)});
        }
        return configure_clients(parser, command);
    }
    if (parser.is_set("dry-run")) {
        return usage_error("--dry-run goes with --add-to, --remove-from or --agents");
    }
    if (readRoots.empty()) {
        readRoots.push_back(std::filesystem::current_path(error));
    }

#if defined(_WIN32)
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#else
    // A client that goes away must not end the process in the middle of a write
    std::signal(SIGPIPE, SIG_IGN);
#endif

    const bool cached = !parser.is_set("no-cache");
    MCPInstanceHub::Options hubOptions;
    hubOptions.client_name = parser.value("name");
    if (cached) {
        hubOptions.cache_dir = user_settings_dir() / "mcp";
    }
    MCPInstanceHub hub(hubOptions);
    hub.refresh();

    // The manifest names the applications on the shared frame and the tools installed next to the gateway
    const std::filesystem::path manifest = parser.is_set("manifest") ? path_from_utf8(parser.value("manifest")) : executable_dir() / "mne_mcp.json";
    MCPApplications::Options appOptions;
    if (!parser.is_set("no-apps")) {
        appOptions.manifest = manifest;
    }
    for (const std::string& dir : parser.values("apps-dir")) {
        appOptions.dirs.emplace_back(path_from_utf8(dir));
    }
    if (appOptions.dirs.empty()) {
        appOptions.dirs.push_back(executable_dir());
    }
    if (cached) {
        appOptions.cache_dir = user_settings_dir() / "mcp" / "applications";
    }
    appOptions.log_dir = user_settings_dir() / "logs";
    appOptions.idle_timeout = milliseconds(idle);
    appOptions.launch_timeout = std::max(milliseconds(timeout), std::chrono::milliseconds(std::chrono::seconds(60)));
    MCPApplications applications(hub, appOptions);
    applications.load();
    for (const MCPApplicationSpec& spec : applications.applications()) {
        if (!spec.error.empty()) {
            std::fputs(std::format("{}: {} is not described: {}\n", kName, spec.application, spec.error).c_str(), stderr);
        }
    }

    MCPToolDirectory::Options toolOptions;
    if (!parser.is_set("no-tools")) {
        if (parser.is_set("tools-dir")) {
            toolOptions.dir = path_from_utf8(parser.value("tools-dir"));
        } else {
            toolOptions.dir = executable_dir();
            const JSONDocument listed = JSONDocument::from_json([&manifest] {
                std::ifstream in(manifest, std::ios::binary);
                return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            }());
            if (listed.is_object()) {
                toolOptions.names = listed.object()["tools"].to_array().to_string_list();
            }
        }
    }
    for (const std::string& file : parser.values("tool")) {
        toolOptions.files.emplace_back(path_from_utf8(file));
    }
    toolOptions.skip = applications.executables();
    toolOptions.skip.emplace_back(kName);
    if (cached) {
        toolOptions.cache_dir = user_settings_dir() / "mcp" / "tools";
    }
    toolOptions.read_roots = readRoots;
    toolOptions.write_roots = writeRoots;
    toolOptions.run_timeout = milliseconds(toolTimeout);
    MCPToolDirectory tools(toolOptions);
    tools.discover();
    for (const std::string& skipped : tools.skipped()) {
        std::fputs(std::format("{}: not offered: {}\n", kName, skipped).c_str(), stderr);
    }

    MCPToolCatalog::Options catalogOptions;
    catalogOptions.scan_executable = parser.is_set("scan") ? std::filesystem::path(parser.value("scan")) : executable_dir() / kScanExecutable;
    catalogOptions.call_timeout = milliseconds(timeout);
    catalogOptions.idle_timeout = milliseconds(idle);
    catalogOptions.applications = &applications;
    catalogOptions.cli_tools = &tools;
    MCPToolCatalog catalog(hub, catalogOptions);

    if (parser.is_set("list-tools")) {
        std::fputs(JSONDocument(JSONObject{{"tools", catalog.tools()}}).to_json().c_str(), stdout);
        return 0;
    }

    if (const AgentConsent consent = read_agent_consent(user_settings_file(), policy_files()); consent.refused()) {
        std::fputs(std::format("{}: AI agents may not use MNE-CPP on this computer ({}); not serving.\n", kName,
                               consent.managed ? "the administrator's policy " + utf8_from_path(consent.policy_file) : std::string("mne_mcp --agents allow lets them again"))
                       .c_str(),
                   stderr);
        return kExitFailed;
    }

    {
        MCPServer server(hub, catalog,
                         MCPServer::Options{.name = "mne-mcp", .title = "MNE-CPP", .version = MNE_CPP_VERSION, .call_log = path_from_utf8(parser.value("log"))});
        if (parser.is_set("log") && !server.logs_calls()) {
            return usage_error(std::format("--log '{}' cannot be written", parser.value("log")));
        }
        hub.start_watching(std::chrono::milliseconds(poll));
        applications.start_reaper(std::min(std::chrono::milliseconds(std::chrono::seconds(1)), milliseconds(idle) / 2));
        std::ios::sync_with_stdio(false);
        server.run(std::cin, stdout);
        hub.stop_watching();
    }
    // The instances the gateway started end with it; those the user started keep running
    applications.stop_all();
    return 0;
}
