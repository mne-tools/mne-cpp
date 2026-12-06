//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     instance_hub.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MCPInstanceHub: discovery through instance files, agent connections, registries and calls.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "instance_hub.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <format>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <utility>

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

constexpr const char* kProtocol = "mne-cpp.control/1";

/** @return The handle of an instance: the stem of its file, "<application>-<pid>". */
std::string instance_id(const ApplicationInstance& instance)
{
    return std::format("{}-{}", instance.application, instance.pid);
}

/** @return Whether a registry entry belongs to the static part, the same in every session of the application. */
bool is_static_entry(const JSONObject& entry)
{
    const std::string_view source = entry["source"].to_string();
    return source != "device" && source != "pipeline";
}

/** @return The entries of a control.registry result. */
std::vector<JSONObject> entries_of(const JSONValue& registry)
{
    std::vector<JSONObject> entries;
    const JSONArray& commands = registry["commands"].to_array();
    entries.reserve(commands.size());
    for (const JSONValue& command : commands) {
        entries.push_back(command.to_object());
    }
    return entries;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

struct MCPInstanceHub::Link
{
    std::string id;
    ApplicationInstance instance;
    std::atomic<bool> dirty{true};
    std::atomic<bool> mayAct{false};

    mutable std::mutex mutex; /**< The members below. */
    std::shared_ptr<ControlClient> client;
    std::vector<JSONObject> commands;
    std::string error;
    std::chrono::steady_clock::time_point lastAttempt{};
    std::chrono::steady_clock::time_point lastStatus{};

    [[nodiscard]] std::shared_ptr<ControlClient> current() const
    {
        const std::lock_guard lock(mutex);
        return client;
    }
};

//=============================================================================================================

JSONObject MCPInstanceView::to_json() const
{
    return JSONObject{{"id", id},
                      {"application", instance.application},
                      {"version", instance.version},
                      {"pid", instance.pid},
                      {"setup", instance.setup},
                      {"devices", JSONArray::from_string_list(instance.devices)},
                      {"started", instance.started},
                      {"connected", connected},
                      {"access", may_act ? "act" : "observe"},
                      {"error", error}};
}

//=============================================================================================================

MCPInstanceHub::MCPInstanceHub(Options options)
: m_options(std::move(options))
{
    load_cache();
}

//=============================================================================================================

MCPInstanceHub::~MCPInstanceHub()
{
    stop_watching();
    std::map<std::string, std::shared_ptr<Link>, std::less<>> links;
    {
        const std::lock_guard lock(m_mutex);
        links.swap(m_links);
    }
    for (auto& [id, link] : links) {
        if (const std::shared_ptr<ControlClient> client = link->current()) {
            client->close();
        }
    }
}

//=============================================================================================================

void MCPInstanceHub::refresh()
{
    const std::lock_guard refreshing(m_refreshMutex);
    std::map<std::string, ApplicationInstance> found;
    for (ApplicationInstance& instance : find_instances()) {
        if (instance.protocol == kProtocol && instance.port != 0) {
            std::string id = instance_id(instance);
            found.emplace(std::move(id), std::move(instance));
        }
    }
    bool instancesChanged = false;
    std::vector<std::shared_ptr<Link>> gone;
    std::vector<std::shared_ptr<Link>> current;
    {
        const std::lock_guard lock(m_mutex);
        for (auto it = m_links.begin(); it != m_links.end();) {
            if (!found.contains(it->first)) {
                gone.push_back(it->second);
                it = m_links.erase(it);
            } else {
                ++it;
            }
        }
        for (auto& [id, instance] : found) {
            auto it = m_links.find(id);
            if (it == m_links.end()) {
                auto link = std::make_shared<Link>();
                link->id = id;
                link->instance = instance;
                it = m_links.emplace(id, std::move(link)).first;
                instancesChanged = true;
            } else if (it->second->instance.setup != instance.setup || it->second->instance.devices != instance.devices) {
                it->second->instance = instance;
                instancesChanged = true;
            }
            current.push_back(it->second);
        }
    }
    for (const std::shared_ptr<Link>& link : gone) {
        if (const std::shared_ptr<ControlClient> client = link->current()) {
            client->close();
        }
        instancesChanged = true;
    }
    bool registryChanged = false;
    std::string changedId;
    for (const std::shared_ptr<Link>& link : current) {
        const std::shared_ptr<ControlClient> client = link->current();
        if (!client || !client->connected()) {
            const bool wasConnected = static_cast<bool>(client);
            connect(link);
            instancesChanged = instancesChanged || wasConnected || link->current();
        }
        if (link->current() && link->dirty.exchange(false) && fetch_registry(link)) {
            registryChanged = true;
            changedId = link->id;
        }
    }
    if (instancesChanged) {
        announce(MCPHubEvent::Instances, {});
    }
    if (registryChanged) {
        announce(MCPHubEvent::Registry, changedId);
    }
}

//=============================================================================================================

void MCPInstanceHub::connect(const std::shared_ptr<Link>& link)
{
    const auto now = std::chrono::steady_clock::now();
    {
        const std::lock_guard lock(link->mutex);
        if (link->lastAttempt != std::chrono::steady_clock::time_point{} && now - link->lastAttempt < m_options.connect_timeout) {
            return;
        }
        link->lastAttempt = now;
        if (link->client) {
            link->client->close();
            link->client.reset();
        }
    }
    auto connected = ControlClient::connect(link->instance, m_options.client_name, ControlClientKind::Agent, m_options.connect_timeout);
    if (!connected) {
        const std::lock_guard lock(link->mutex);
        link->error = connected.error().message;
        return;
    }
    std::shared_ptr<ControlClient> client(std::move(*connected));
    link->mayAct.store(client->welcome()["client"]["access"].to_string() == "act");
    const std::weak_ptr<Link> weak = link;
    client->set_notification_handler([this, weak](std::string_view method, const JSONObject& params) {
        if (const std::shared_ptr<Link> target = weak.lock()) {
            on_notification(target, method, params);
        }
    });
    std::ignore = client->subscribe({"registry.changed", "control.access", "observe.status", "events.appended"});
    link->dirty.store(true);
    const std::lock_guard lock(link->mutex);
    link->client = std::move(client);
    link->error.clear();
}

//=============================================================================================================

bool MCPInstanceHub::fetch_registry(const std::shared_ptr<Link>& link)
{
    const std::shared_ptr<ControlClient> client = link->current();
    const CommandOutcome registry = client->call("control.registry", JSONObject(), m_options.connect_timeout);
    if (!registry) {
        link->dirty.store(true);
        return false;
    }
    std::vector<JSONObject> commands = entries_of(*registry);
    {
        const std::lock_guard lock(link->mutex);
        if (commands == link->commands) {
            return false;
        }
        link->commands = commands;
    }
    // The cache keeps what every session of the application has, without the state of this one
    std::erase_if(commands, [](const JSONObject& entry) { return !is_static_entry(entry); });
    for (JSONObject& entry : commands) {
        entry.remove("enabled");
    }
    store_cache(link->instance.application, commands);
    return true;
}

//=============================================================================================================

void MCPInstanceHub::on_notification(const std::shared_ptr<Link>& link, std::string_view method, const JSONObject& params)
{
    if (method == "registry.changed") {
        link->dirty.store(true);
        wake();
    } else if (method == "control.access") {
        link->mayAct.store(params["agents_may_act"].to_bool(false));
        announce(MCPHubEvent::Instances, {});
    } else if (method == "observe.status") {
        const auto now = std::chrono::steady_clock::now();
        {
            const std::lock_guard lock(link->mutex);
            if (now - link->lastStatus < m_options.status_interval) {
                return;
            }
            link->lastStatus = now;
        }
        announce(MCPHubEvent::Status, link->id);
    } else if (method == "events.appended" && params["kind"].to_string() == "alert") {
        announce(MCPHubEvent::Alerts, link->id);
    }
}

//=============================================================================================================

void MCPInstanceHub::start_watching(std::chrono::milliseconds period)
{
    if (m_watcher.joinable()) {
        return;
    }
    {
        const std::lock_guard lock(m_wakeMutex);
        m_stopRequested = false;
    }
    m_watcher = std::thread([this, period] {
        std::unique_lock lock(m_wakeMutex);
        while (!m_stopRequested) {
            m_wake.wait_for(lock, period, [this] { return m_stopRequested || m_wakeRequested; });
            if (m_stopRequested) {
                break;
            }
            m_wakeRequested = false;
            lock.unlock();
            refresh();
            lock.lock();
        }
    });
}

//=============================================================================================================

void MCPInstanceHub::stop_watching()
{
    {
        const std::lock_guard lock(m_wakeMutex);
        m_stopRequested = true;
    }
    m_wake.notify_all();
    if (m_watcher.joinable()) {
        m_watcher.join();
    }
}

//=============================================================================================================

void MCPInstanceHub::wake()
{
    {
        const std::lock_guard lock(m_wakeMutex);
        m_wakeRequested = true;
    }
    m_wake.notify_all();
}

//=============================================================================================================

void MCPInstanceHub::set_listener(Listener listener)
{
    const std::lock_guard lock(m_listenerMutex);
    m_listener = std::move(listener);
}

//=============================================================================================================

void MCPInstanceHub::announce(MCPHubEvent event, const std::string& instance) const
{
    // Held during the call, so set_listener(nullptr) waits for a listener that runs
    const std::lock_guard lock(m_listenerMutex);
    if (m_listener) {
        m_listener(event, instance);
    }
}

//=============================================================================================================

std::vector<MCPInstanceView> MCPInstanceHub::instances() const
{
    std::vector<std::shared_ptr<Link>> links;
    {
        const std::lock_guard lock(m_mutex);
        links.reserve(m_links.size());
        for (const auto& [id, link] : m_links) {
            links.push_back(link);
        }
    }
    std::vector<MCPInstanceView> views;
    views.reserve(links.size());
    for (const std::shared_ptr<Link>& link : links) {
        MCPInstanceView view;
        view.id = link->id;
        view.may_act = link->mayAct.load();
        const std::lock_guard lock(link->mutex);
        view.instance = link->instance;
        view.connected = link->client && link->client->connected();
        view.commands = link->commands;
        view.error = link->error;
        views.push_back(std::move(view));
    }
    return views;
}

//=============================================================================================================

std::optional<MCPInstanceView> MCPInstanceHub::instance(std::string_view id) const
{
    for (MCPInstanceView& view : instances()) {
        if (view.id == id) {
            return std::move(view);
        }
    }
    return std::nullopt;
}

//=============================================================================================================

std::map<std::string, std::vector<JSONObject>> MCPInstanceHub::cached_registries() const
{
    std::set<std::string> running;
    {
        const std::lock_guard lock(m_mutex);
        for (const auto& [id, link] : m_links) {
            running.insert(link->instance.application);
        }
    }
    std::map<std::string, std::vector<JSONObject>> cached;
    const std::lock_guard lock(m_mutex);
    for (const auto& [application, commands] : m_cache) {
        if (!running.contains(application)) {
            cached.emplace(application, commands);
        }
    }
    return cached;
}

//=============================================================================================================

CommandOutcome MCPInstanceHub::call(std::string_view id, std::string_view method, const JSONObject& params, std::chrono::milliseconds timeout)
{
    std::shared_ptr<Link> link;
    {
        const std::lock_guard lock(m_mutex);
        if (const auto it = m_links.find(id); it != m_links.end()) {
            link = it->second;
        }
    }
    if (!link) {
        return std::unexpected(CommandError{"unknown_instance", std::format("no running application '{}'", id), "mne_instances lists the running applications."});
    }
    std::shared_ptr<ControlClient> client = link->current();
    if (!client || !client->connected()) {
        {
            const std::lock_guard lock(link->mutex);
            link->lastAttempt = {};
        }
        connect(link);
        client = link->current();
        if (!client) {
            const std::lock_guard lock(link->mutex);
            return std::unexpected(CommandError{"disconnected", std::format("cannot reach '{}': {}", id, link->error), "The application may have ended; mne_instances lists the running ones."});
        }
    }
    return client->call(method, params, timeout);
}

//=============================================================================================================

void MCPInstanceHub::load_cache()
{
    std::error_code error;
    if (m_options.cache_dir.empty() || !std::filesystem::is_directory(m_options.cache_dir, error)) {
        return;
    }
    constexpr std::string_view suffix = ".registry.json";
    for (const auto& file : std::filesystem::directory_iterator(m_options.cache_dir, error)) {
        const std::string name = file.path().filename().string();
        if (name.size() <= suffix.size() || !name.ends_with(suffix)) {
            continue;
        }
        std::ifstream in(file.path(), std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        const JSONDocument document = JSONDocument::from_json(text.str());
        if (document.is_object()) {
            m_cache[name.substr(0, name.size() - suffix.size())] = entries_of(JSONValue(document.object()));
        }
    }
}

//=============================================================================================================

void MCPInstanceHub::store_cache(const std::string& application, const std::vector<JSONObject>& commands)
{
    {
        const std::lock_guard lock(m_mutex);
        if (const auto it = m_cache.find(application); it != m_cache.end() && it->second == commands) {
            return;
        }
        m_cache[application] = commands;
    }
    if (m_options.cache_dir.empty()) {
        return;
    }
    std::error_code error;
    std::filesystem::create_directories(m_options.cache_dir, error);
    JSONArray list;
    list.reserve(commands.size());
    for (const JSONObject& command : commands) {
        list.append(command);
    }
    const std::filesystem::path file = m_options.cache_dir / (application + ".registry.json");
    const std::filesystem::path temporary = m_options.cache_dir / (application + ".registry.json.tmp");
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out << JSONDocument(JSONObject{{"schema", "mne-cpp.command-registry/1"}, {"application", application}, {"commands", list}}).to_json();
    }
    std::filesystem::rename(temporary, file, error);
}
