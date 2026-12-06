//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     tool_catalog.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MCPToolCatalog: the MCP tools and resources of the gateway, generated from the registries it reaches.
 *
 * Few tools per resource, each with an "action" parameter (Automation Architecture, "Tool design"): mne_instances,
 * mne_setup, mne_device, mne_pipeline, mne_acquisition, mne_observe and mne_command. An action runs one registry entry
 * of an application; its parameters, result schema, description, examples and effects come from that entry, and the
 * tool's annotations from the effects of all entries it can run. Device controls and node parameters, which come and
 * go at run time, are addressed by name through mne_device and mne_pipeline, and every entry of every registry is
 * reachable through mne_command, so every command of MNE Scan is an MCP tool call.
 */

#ifndef MNE_MCP_TOOL_CATALOG_H
#define MNE_MCP_TOOL_CATALOG_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "instance_hub.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <chrono>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mcpgateway
//=============================================================================================================

namespace mcpgateway
{

//=============================================================================================================
/**
 * @brief A JSON-RPC error of an MCP request: its code, message and data.
 *
 * @since 3.0.0
 */
struct MCPProtocolError
{
    int code = 0;           /**< JSON-RPC error code, e.g. -32602. */
    std::string message{};  /**< What went wrong. */
    mne::JSONObject data{}; /**< Details; empty for none. */
};

//=============================================================================================================
/**
 * @brief The MCP tools and resources of the gateway: generated from the registries, run through MCPInstanceHub.
 *
 * @since 3.0.0
 */
class MCPToolCatalog
{
public:
    /** @brief How the catalog starts applications and how long it waits for them. */
    struct Options
    {
        std::filesystem::path scan_executable{};                                 /**< mne_scan, for mne_instances launch. */
        std::chrono::milliseconds call_timeout{std::chrono::seconds(30)};        /**< Longest wait for an application's reply. */
        std::chrono::milliseconds launch_timeout{std::chrono::seconds(60)};      /**< Longest wait for a launched service. */
        std::chrono::milliseconds poll_interval{std::chrono::milliseconds(200)}; /**< Interval of mne_observe wait. */
    };

    //=========================================================================================================
    /**
     * @param[in] hub       The applications; it must outlive the catalog.
     * @param[in] options   Executables and timeouts.
     */
    MCPToolCatalog(MCPInstanceHub& hub, Options options);

    /** @return The tools (MCP Tool objects) in a fixed order, generated from the registries the hub reaches. */
    [[nodiscard]] mne::JSONArray tools() const;

    //=========================================================================================================
    /**
     * Runs a tool.
     *
     * @param[in] name        The tool.
     * @param[in] arguments   Its arguments.
     * @param[in] cancelled   Set when the client cancels the request; long actions stop then.
     *
     * @return The CallToolResult ({"content", "structuredContent", "isError"}), or a protocol error (an unknown tool).
     */
    [[nodiscard]] std::expected<mne::JSONObject, MCPProtocolError> call(std::string_view name, const mne::JSONObject& arguments,
                                                                        const std::atomic<bool>& cancelled);

    /** @return The resources: the list of applications and the status, alerts and results of each. */
    [[nodiscard]] mne::JSONArray resources() const;

    /** @return The resource templates of the per-application resources. */
    [[nodiscard]] static mne::JSONArray resource_templates();

    //=========================================================================================================
    /**
     * @param[in] uri   A resource.
     *
     * @return Its contents ([{"uri", "mimeType", "text"}]), or -32602 if there is no such resource.
     */
    [[nodiscard]] std::expected<mne::JSONArray, MCPProtocolError> read(std::string_view uri);

    //=========================================================================================================
    /**
     * @param[in] event      A change the hub reported.
     * @param[in] instance   The application it concerns.
     *
     * @return The resources it updates.
     */
    [[nodiscard]] static std::vector<std::string> updated_resources(MCPHubEvent event, const std::string& instance);

private:
    MCPInstanceHub& m_hub;
    Options m_options;
};

} // namespace mcpgateway

#endif // MNE_MCP_TOOL_CATALOG_H
