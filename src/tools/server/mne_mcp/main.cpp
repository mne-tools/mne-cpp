//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    mne_mcp, the MCP gateway (`mne mcp`): serves the running MNE-CPP applications to agents over stdio.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "instance_hub.h"
#include "mcp_server.h"
#include "tool_catalog.h"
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
#include <format>
#include <iostream>
#include <string>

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
constexpr int kExitUsage = 2;

#if defined(_WIN32)
constexpr const char* kScanExecutable = "mne_scan.exe";
#else
constexpr const char* kScanExecutable = "mne_scan";
#endif

/** Writes a usage error for people and returns its exit code. */
int usage_error(const std::string& message)
{
    std::fputs(std::format("{}: error (usage): {}\n{} --help lists the options.\n", kName, message, kName).c_str(), stderr);
    return kExitUsage;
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
        "through its instance file, with tools generated from the applications' command registries. Agents observe "
        "only until the operator grants them to act in the application.\n\n"
        "Configure it in an MCP client as the command `mne_mcp` without arguments. Exit codes: 0 when standard input "
        "closes, 2 on a usage error.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"name"}, "Name this client shows in the applications (default \"mne mcp\").", "text", "mne mcp"});
    parser.add_option({{"scan"}, "The mne_scan executable that mne_instances launch starts (default: next to mne_mcp).", "file", ""});
    parser.add_option({{"poll"}, "Milliseconds between two looks for applications (default 500).", "ms", "500"});
    parser.add_option({{"timeout"}, "Seconds to wait for an application's reply (default 30).", "s", "30"});
    parser.add_option({{"list-tools"}, "Write the tools (as tools/list returns them) as JSON to standard output and exit.", "", ""});
    parser.add_option({{"no-cache"}, "Neither read nor write the registries remembered in <settings>/mcp.", "", ""});
    if (!parser.parse(argc, argv)) {
        return usage_error(parser.error_text());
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
    try {
        poll = std::stoi(parser.value("poll"));
        timeout = std::stod(parser.value("timeout"));
    } catch (const std::exception&) {
        return usage_error("--poll and --timeout take numbers");
    }
    if (poll < 10 || timeout <= 0.0) {
        return usage_error("--poll must be at least 10 ms and --timeout positive");
    }

#if defined(_WIN32)
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#else
    // A client that goes away must not end the process in the middle of a write
    std::signal(SIGPIPE, SIG_IGN);
#endif

    MCPInstanceHub::Options hubOptions;
    hubOptions.client_name = parser.value("name");
    if (!parser.is_set("no-cache")) {
        hubOptions.cache_dir = user_settings_dir() / "mcp";
    }
    MCPInstanceHub hub(hubOptions);
    hub.refresh();

    MCPToolCatalog::Options catalogOptions;
    catalogOptions.scan_executable = parser.is_set("scan") ? std::filesystem::path(parser.value("scan")) : executable_dir() / kScanExecutable;
    catalogOptions.call_timeout = std::chrono::milliseconds(static_cast<std::int64_t>(timeout * 1000.0));
    MCPToolCatalog catalog(hub, catalogOptions);

    if (parser.is_set("list-tools")) {
        std::fputs(JSONDocument(JSONObject{{"tools", catalog.tools()}}).to_json().c_str(), stdout);
        return 0;
    }

    {
        MCPServer server(hub, catalog, MCPServer::Options{.name = "mne-mcp", .title = "MNE-CPP", .version = MNE_CPP_VERSION});
        hub.start_watching(std::chrono::milliseconds(poll));
        std::ios::sync_with_stdio(false);
        server.run(std::cin, stdout);
        hub.stop_watching();
    }
    return 0;
}
