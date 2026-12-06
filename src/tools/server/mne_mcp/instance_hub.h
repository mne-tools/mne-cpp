//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     instance_hub.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MCPInstanceHub: the running MNE-CPP applications the gateway reaches, found through their instance files.
 */

#ifndef MNE_MCP_INSTANCE_HUB_H
#define MNE_MCP_INSTANCE_HUB_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/engine/engine.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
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
 * @brief What changed in the reachable applications, as MCPInstanceHub reports it.
 *
 * @since 3.0.0
 */
enum class MCPHubEvent : std::uint8_t
{
    Instances, /**< An application appeared or disappeared, or its access changed. */
    Registry,  /**< The registry of an application changed (a device opened, a setup loaded). */
    Status,    /**< An application pushed its status. */
    Alerts     /**< An application raised an alert. */
};

//=============================================================================================================
/**
 * @brief A reachable application as the gateway sees it: its instance file, connection, access and registry.
 *
 * @since 3.0.0
 */
struct MCPInstanceView
{
    std::string id{};                        /**< Stable handle: "<application>-<pid>", the stem of the instance file. */
    mne::ApplicationInstance instance{};     /**< The instance file. */
    bool connected = false;                  /**< Whether the gateway is connected to its control channel. */
    bool may_act = false;                    /**< Whether agents may act in its session (the operator granted it). */
    std::vector<mne::JSONObject> commands{}; /**< Its registry entries (control.registry), ascending by id. */
    std::string error{};                     /**< Why the gateway is not connected; empty if it is. */

    /** @return {"id", "application", "version", "pid", "setup", "devices", "started", "connected", "access"}. */
    [[nodiscard]] mne::JSONObject to_json() const;
};

//=============================================================================================================
/**
 * Finds the running MNE-CPP applications through their instance files (find_instances()), connects to each control
 * channel as an agent client with the token of its file, keeps a copy of each registry current (registry.changed)
 * and reports changes. A watcher thread repeats the discovery; calls go to one application by its id. The static
 * part of each registry is remembered per application, so the tools stay described while the application is not
 * running.
 *
 * @brief The applications the MCP gateway reaches: discovery, agent connections, registries and calls.
 *
 * @since 3.0.0
 */
class MCPInstanceHub
{
public:
    /** Receives a change and the id of the application it concerns (empty for Instances). */
    using Listener = std::function<void(MCPHubEvent event, const std::string& instance)>;

    /** @brief How the hub connects. */
    struct Options
    {
        std::string client_name{"mne mcp"};                                 /**< Name the applications show for this client. */
        std::chrono::milliseconds connect_timeout{std::chrono::seconds(3)}; /**< Longest wait for a connection and its hello. */
        std::chrono::milliseconds status_interval{std::chrono::seconds(2)}; /**< Shortest interval between Status events of one application. */
        std::filesystem::path cache_dir{};                                  /**< Folder of the registry cache; empty for none. */
    };

    /** @param[in] options   How to connect. */
    explicit MCPInstanceHub(Options options);

    /** Stops watching and closes every connection. */
    ~MCPInstanceHub();

    MCPInstanceHub(const MCPInstanceHub&) = delete;
    MCPInstanceHub& operator=(const MCPInstanceHub&) = delete;
    MCPInstanceHub(MCPInstanceHub&&) = delete;
    MCPInstanceHub& operator=(MCPInstanceHub&&) = delete;

    /** Reads the instance files, connects to new applications, drops gone ones and fetches changed registries. */
    void refresh();

    /** @param[in] period   Repeats refresh() on a thread of its own at this period, and at once after registry.changed. */
    void start_watching(std::chrono::milliseconds period);

    /** Stops the watcher thread; idempotent. */
    void stop_watching();

    /** @param[in] listener   Receives the changes; null for none. Called on the watcher or a connection's thread. */
    void set_listener(Listener listener);

    /** @return The reachable applications, ascending by id. */
    [[nodiscard]] std::vector<MCPInstanceView> instances() const;

    /** @param[in] id   An application id. @return It, or nullopt. */
    [[nodiscard]] std::optional<MCPInstanceView> instance(std::string_view id) const;

    /** @return The remembered static registry entries per application, of applications without a running instance. */
    [[nodiscard]] std::map<std::string, std::vector<mne::JSONObject>> cached_registries() const;

    //=========================================================================================================
    /**
     * Calls a method of an application's control channel; connects again first if the connection was lost.
     *
     * @param[in] id        The application.
     * @param[in] method    A registry entry or a control.* method.
     * @param[in] params    Its parameters.
     * @param[in] timeout   Longest wait for the result.
     *
     * @return The result, or the application's structured error, or unknown_instance / disconnected.
     */
    [[nodiscard]] mne::CommandOutcome call(std::string_view id, std::string_view method, const mne::JSONObject& params,
                                           std::chrono::milliseconds timeout);

private:
    struct Link;

    void connect(const std::shared_ptr<Link>& link);
    bool fetch_registry(const std::shared_ptr<Link>& link);
    void on_notification(const std::shared_ptr<Link>& link, std::string_view method, const mne::JSONObject& params);
    void announce(MCPHubEvent event, const std::string& instance) const;
    void wake();
    void load_cache();
    void store_cache(const std::string& application, const std::vector<mne::JSONObject>& commands);

    Options m_options;
    mutable std::mutex m_mutex;
    std::map<std::string, std::shared_ptr<Link>, std::less<>> m_links;
    std::map<std::string, std::vector<mne::JSONObject>> m_cache;
    mutable std::mutex m_listenerMutex;
    Listener m_listener;

    std::mutex m_refreshMutex;
    std::mutex m_wakeMutex;
    std::condition_variable m_wake;
    bool m_wakeRequested = false;
    bool m_stopRequested = false;
    std::thread m_watcher;
};

} // namespace mcpgateway

#endif // MNE_MCP_INSTANCE_HUB_H
