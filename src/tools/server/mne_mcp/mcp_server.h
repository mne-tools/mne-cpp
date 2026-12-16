//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mcp_server.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MCPServer: the Model Context Protocol over stdio, stateless (2026-07-28) and with the initialize handshake
 *           of earlier revisions.
 *
 * Transport: newline-delimited JSON-RPC 2.0 on standard input and output (stdio transport); logs go to standard
 * error. The server is dual-era (MCP "Versioning and Compatibility"): a request whose _meta carries
 * io.modelcontextprotocol/protocolVersion 2026-07-28 and io.modelcontextprotocol/clientCapabilities is served
 * statelessly; initialize selects the semantics of 2025-11-25 (or an earlier revision the client asks for) for the
 * rest of the process, as today's clients expect. Methods: server/discover, initialize, ping, tools/list, tools/call,
 * resources/list, resources/templates/list, resources/read, subscriptions/listen (2026-07-28), resources/subscribe and
 * resources/unsubscribe (earlier revisions), notifications/cancelled. tools/call and resources/read run on threads of
 * their own, so a long call (mne_observe wait) does not hold the others and can be cancelled.
 *
 * Long jobs (the runs of command-line tools) use the Tasks extension (io.modelcontextprotocol/tasks) when a
 * 2026-07-28 client declares it in its per-request capabilities: tools/call returns a task at once, and tasks/get,
 * tasks/update and tasks/cancel follow it. Otherwise the call answers when it is done; a request with a progressToken
 * receives notifications/progress meanwhile, in both eras.
 *
 * With a call log (Options::call_log, `mne_mcp --log <file>`) every tools/call appends one JSON line when it ends:
 * {"time": its start (ISO 8601), "tool", "arguments", "seconds", "ok", and "error" {"code", "message", "hint"} when it
 * failed or "result" (the structured result) when it did not; "instance" and "command" when an application answered,
 * "cancelled" when the client cancelled it or went away before the answer}. The agent runner of the workflow
 * scenarios reads its metrics from it.
 */

#ifndef MNE_MCP_MCP_SERVER_H
#define MNE_MCP_MCP_SERVER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "tool_catalog.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <istream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mcpgateway
//=============================================================================================================

namespace mcpgateway
{

//=============================================================================================================
/**
 * @brief The MCP server of the gateway over stdio: dual-era protocol, tools, resources and subscriptions.
 *
 * @since 3.0.0
 */
class MCPServer
{
public:
    /** @brief How the server introduces itself. */
    struct Options
    {
        std::string name{"mne-mcp"};      /**< serverInfo name. */
        std::string title{"MNE-CPP"};     /**< serverInfo title. */
        std::string version{};            /**< serverInfo version. */
        std::filesystem::path call_log{}; /**< When set, one JSON line per tools/call is appended to it (log_call()). */
    };

    //=========================================================================================================
    /**
     * @param[in] hub       The applications; it must outlive the server.
     * @param[in] catalog   The tools and resources; it must outlive the server.
     * @param[in] options   Name and version.
     */
    MCPServer(MCPInstanceHub& hub, MCPToolCatalog& catalog, Options options);

    /** Stops listening to the hub and waits for running calls. */
    ~MCPServer();

    MCPServer(const MCPServer&) = delete;
    MCPServer& operator=(const MCPServer&) = delete;
    MCPServer(MCPServer&&) = delete;
    MCPServer& operator=(MCPServer&&) = delete;

    //=========================================================================================================
    /**
     * Serves until @p in ends: reads one message per line and writes the answers and notifications to @p out.
     *
     * @param[in] in    Standard input.
     * @param[in] out   Standard output.
     */
    void run(std::istream& in, std::FILE* out);

    /** @return Whether the call log of Options::call_log could be opened; false without one. */
    [[nodiscard]] bool logs_calls() const;

    /** @return The protocol revisions the server speaks, newest first. */
    [[nodiscard]] static std::vector<std::string> supported_versions();

private:
    /** @brief An open subscriptions/listen stream, or the legacy subscriptions of the process. */
    struct Subscription
    {
        mne::JSONValue id{};          /**< The request id of subscriptions/listen; null for legacy. */
        bool tools = false;           /**< notifications/tools/list_changed. */
        bool resources = false;       /**< notifications/resources/list_changed. */
        std::set<std::string> uris{}; /**< notifications/resources/updated of these resources. */
    };

    /** @brief A tools/call or resources/read on a thread of its own. */
    struct Worker
    {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done;
    };

    /** @brief A task of the Tasks extension: a tools/call that runs while the client polls. */
    struct Task
    {
        std::string id;
        std::string status{"working"};
        std::string message;
        std::string created;
        std::string updated;
        std::chrono::steady_clock::time_point expires;
        mne::JSONObject result;
        mne::JSONObject error;
        std::shared_ptr<std::atomic<bool>> cancelled;
    };

    void handle_line(std::string_view line);
    void handle_request(const mne::JSONValue& id, const std::string& method, const mne::JSONObject& params);
    void handle_notification(const std::string& method, const mne::JSONObject& params);
    void serve(const mne::JSONValue& id, const std::string& method, const mne::JSONObject& params);
    void listen(const mne::JSONValue& id, const mne::JSONObject& params);
    void call_tool(const mne::JSONValue& id, const mne::JSONObject& params);
    void serve_task(const mne::JSONValue& id, const std::string& method, const mne::JSONObject& params);
    [[nodiscard]] mne::JSONObject task_json(const Task& task) const;
    void on_hub(MCPHubEvent event, const std::string& instance);
    void send(const mne::JSONObject& message);
    void send_result(const mne::JSONValue& id, mne::JSONObject result);
    void send_error(const mne::JSONValue& id, int code, std::string_view message, const mne::JSONObject& data = {});
    void notify(const Subscription& subscription, std::string_view method, mne::JSONObject params);
    void reap_workers(bool all);
    void log_call(const mne::JSONObject& entry);
    [[nodiscard]] mne::JSONObject capabilities() const;
    [[nodiscard]] mne::JSONObject server_info() const;

    MCPInstanceHub& m_hub;
    MCPToolCatalog& m_catalog;
    Options m_options;

    std::mutex m_outMutex;
    std::FILE* m_out = nullptr;

    std::mutex m_logMutex; /**< m_log. */
    std::ofstream m_log;   /**< The call log, when Options::call_log is set. */

    std::mutex m_mutex; /**< The members below. */
    std::map<std::string, Subscription> m_subscriptions;
    Subscription m_legacy;
    std::string m_legacyVersion;
    std::string m_toolsText;
    std::string m_resourcesText;
    std::map<std::string, std::shared_ptr<std::atomic<bool>>> m_active;
    std::vector<Worker> m_workers;
    std::map<std::string, Task> m_tasks;
    std::uint64_t m_taskCounter = 0;
};

} // namespace mcpgateway

#endif // MNE_MCP_MCP_SERVER_H
