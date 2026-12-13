//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     launcher_service.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    LauncherBackgroundService: MNE Launcher's background process.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "launcher_service.h"

#include <mne/base/base.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <format>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

std::unexpected<LauncherError> refuse(std::string code, std::string message)
{
    return std::unexpected(LauncherError{.code = std::move(code), .message = std::move(message), .hint = {}, .details = {}});
}

std::string plural(std::size_t count, const char* one, const char* many)
{
    return std::format("{} {}", count, count == 1 ? one : many);
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

LauncherBackgroundService::LauncherBackgroundService(Options options)
: m_options(std::move(options))
, m_launcher(m_options.launcher ? m_options.launcher : std::make_shared<Launcher>(m_options.environment.launcher))
, m_control(std::make_shared<LauncherBackgroundControl>(m_options.environment.background()))
{
    m_state = LauncherBackgroundState::read(m_control->state_file);
    // launcher.background.disable through the gateway ends this process cleanly
    m_control->stop = [this](std::int64_t pid) {
        if (pid == current_process_id()) {
            request_quit();
            return true;
        }
        return terminate_process(pid, false);
    };
}

//=============================================================================================================

LauncherBackgroundService::~LauncherBackgroundService()
{
    stop();
}

//=============================================================================================================

LauncherBackgroundService::Clock::time_point LauncherBackgroundService::now() const
{
    return m_options.now ? m_options.now() : Clock::now();
}

//=============================================================================================================

LauncherExpected<void> LauncherBackgroundService::start()
{
    if (!LauncherBackgroundSettings::read(m_control->settings_file, m_control->policy_files).enabled) {
        return refuse("off", "the background process of MNE Launcher is turned off (mne_launcher background on turns it on)");
    }
    const std::lock_guard lock(m_stateMutex);
    m_state = LauncherBackgroundState::read(m_control->state_file);
    if (m_state.pid != current_process_id() && m_state.running()) {
        return refuse("running", std::format("the background process of MNE Launcher runs already (pid {})", m_state.pid));
    }
    m_state.pid = current_process_id();
    m_state.started = format_iso8601(std::chrono::time_point_cast<std::chrono::milliseconds>(Clock::now()));
    m_state.gateway = false;
    m_state.gateway_port = 0;
    std::ignore = m_state.write(m_control->state_file);
    m_started = true;
    return {};
}

//=============================================================================================================

void LauncherBackgroundService::stop()
{
    if (!m_started) {
        return;
    }
    close_gateway();
    const std::lock_guard lock(m_stateMutex);
    // Another process may have taken over meanwhile: its pid stays
    const LauncherBackgroundState onDisk = LauncherBackgroundState::read(m_control->state_file);
    m_state.pid = onDisk.pid == current_process_id() || onDisk.pid == 0 ? 0 : onDisk.pid;
    m_state.started.clear();
    m_state.gateway = false;
    m_state.gateway_port = 0;
    std::ignore = m_state.write(m_control->state_file);
    m_started = false;
}

//=============================================================================================================

void LauncherBackgroundService::save()
{
    const std::lock_guard lock(m_stateMutex);
    std::ignore = m_state.write(m_control->state_file);
}

//=============================================================================================================

std::chrono::milliseconds LauncherBackgroundService::step()
{
    if (m_quit.load()) {
        return std::chrono::milliseconds{0};
    }
    if (!LauncherBackgroundSettings::read(m_control->settings_file, m_control->policy_files).enabled) {
        // Turned off by the person or the policy: the process ends
        request_quit();
        return std::chrono::milliseconds{0};
    }
    update_gateway();
    bool due = m_checkNow.exchange(false);
    {
        const std::lock_guard lock(m_stateMutex);
        due = due || m_state.schedule.due(now());
    }
    if (due) {
        check();
    }
    const std::lock_guard lock(m_stateMutex);
    return std::clamp(m_state.schedule.wait(now()), std::chrono::milliseconds{1}, m_options.heartbeat);
}

//=============================================================================================================

void LauncherBackgroundService::check()
{
    const NetworkState network = m_options.network ? m_options.network() : probe_network_state();
    const Clock::time_point at = now();
    {
        const std::lock_guard lock(m_stateMutex);
        m_state.network = network;
    }
    if (!network.online) {
        const std::lock_guard lock(m_stateMutex);
        m_state.schedule.failed(at, "offline");
        std::ignore = m_state.write(m_control->state_file);
        return;
    }
    LauncherTask task;
    task.cancelled = [this]() {
        return m_quit.load();
    };
    JSONObject status;
    {
        const std::scoped_lock turn(*m_turns);
        status = m_launcher->status(true, task);
    }
    if (status["manifest_error"].is_object()) {
        const std::lock_guard lock(m_stateMutex);
        m_state.schedule.failed(at, status["manifest_error"]["message"].to_std_string());
        std::ignore = m_state.write(m_control->state_file);
        return;
    }
    std::vector<std::string> updates;
    for (const JSONValue& row : status["components"].to_array()) {
        if (row["installed"].is_object() && row["update_available"].to_bool()) {
            updates.push_back(row["id"].to_std_string());
        }
    }
    const LauncherBackgroundSettings settings = LauncherBackgroundSettings::read(m_control->settings_file, m_control->policy_files);
    std::string error;
    std::vector<std::string> downloaded;
    std::vector<std::string> installed;
    {
        const std::scoped_lock turn(*m_turns);
        if (!updates.empty() && settings.may_download(network)) {
            if (auto fetched = m_launcher->prefetch(updates, task); !fetched) {
                error = "download: " + fetched.error().message;
            }
        }
        const JSONObject now = m_launcher->status(false);
        for (const JSONValue& row : now["components"].to_array()) {
            if (row["update_downloaded"].to_bool()) {
                downloaded.push_back(row["id"].to_std_string());
            }
        }
        if (settings.install && error.empty()) {
            // Only what does not run, and nothing while MNE Scan acquires: the rest stays staged for later
            for (const std::string& id : downloaded) {
                if (!m_launcher->locked_out().empty()) {
                    break;
                }
                const std::optional<InstalledComponent> there = m_launcher->find_installed(id);
                if (!there || !m_launcher->running_programs(*there).empty()) {
                    continue;
                }
                if (m_launcher->update({id}, task)) {
                    installed.push_back(id);
                }
            }
        }
    }
    const std::lock_guard lock(m_stateMutex);
    for (const std::string& id : installed) {
        std::erase(updates, id);
        std::erase(downloaded, id);
    }
    m_state.updates = updates;
    m_state.downloaded = downloaded;
    m_state.installed.insert(m_state.installed.end(), installed.begin(), installed.end());
    if (error.empty()) {
        m_state.schedule.checked(at);
    } else {
        m_state.schedule.failed(at, error);
    }
    std::ignore = m_state.write(m_control->state_file);
}

//=============================================================================================================

void LauncherBackgroundService::update_gateway()
{
    const bool allowed = read_agent_consent(m_control->settings_file, m_control->policy_files).allowed.value_or(false);
    if (allowed && !m_server) {
        open_gateway();
    } else if (!allowed && m_server) {
        close_gateway();
    }
}

//=============================================================================================================

void LauncherBackgroundService::open_gateway()
{
    m_registry = std::make_unique<CommandRegistry>();
    std::vector<CommandEntry> entries;
    LauncherTask task;
    task.cancelled = [this]() {
        return m_quit.load();
    };
    for (LauncherCommand& command : launcher_commands(m_launcher, m_turns)) {
        if (command.work) {
            command.entry.kind = CommandKind::Command;
            command.entry.handler = [work = std::move(command.work), task](const JSONObject& params) {
                return work(params, task);
            };
        }
        entries.push_back(std::move(command.entry));
    }
    for (CommandEntry& entry : background_commands(m_control)) {
        entries.push_back(std::move(entry));
    }
    if (!m_registry->add_all(std::move(entries))) {
        m_registry.reset();
        return;
    }
    ControlServer::Options options;
    options.application = "mne_launcher";
    options.version = m_options.version;
    // Agents were allowed by the person: they may act
    options.agents_may_act = true;
    auto started = ControlServer::start(*m_registry, std::move(options));
    if (!started) {
        m_registry.reset();
        return;
    }
    m_server = std::move(*started);
    m_instance = ApplicationInstance{};
    m_instance.application = "mne_launcher";
    m_instance.version = m_options.version;
    m_instance.pid = current_process_id();
    m_instance.host = m_server->address();
    m_instance.port = m_server->port();
    m_instance.token = m_server->token();
    m_instance.started = format_iso8601(std::chrono::time_point_cast<std::chrono::milliseconds>(Clock::now()), true);
    if (!write_instance_file(m_instance)) {
        m_server->stop();
        m_server.reset();
        m_registry.reset();
        return;
    }
    const std::lock_guard lock(m_stateMutex);
    m_state.gateway = true;
    m_state.gateway_port = m_instance.port;
    std::ignore = m_state.write(m_control->state_file);
}

//=============================================================================================================

void LauncherBackgroundService::close_gateway()
{
    if (!m_server) {
        return;
    }
    remove_instance_file(m_instance);
    m_server->stop();
    m_server.reset();
    m_registry.reset();
    const std::lock_guard lock(m_stateMutex);
    m_state.gateway = false;
    m_state.gateway_port = 0;
    std::ignore = m_state.write(m_control->state_file);
}

//=============================================================================================================

int LauncherBackgroundService::run(const Wait& wait, const std::function<void(const std::vector<BackgroundMenuItem>&, const std::string&)>& menu_changed,
                                   const std::atomic<bool>& interrupted)
{
    if (auto started = start(); !started) {
        std::fputs(std::format("mne_launcher_gui: {}\n", started.error().message).c_str(), stderr);
        return started.error().code == "running" || started.error().code == "off" ? 0 : 1;
    }
    std::vector<std::string> shown;
    while (!m_quit.load() && !interrupted.load()) {
        const std::chrono::milliseconds sleep = step();
        const std::vector<BackgroundMenuItem> items = menu();
        std::vector<std::string> labels;
        for (const BackgroundMenuItem& item : items) {
            labels.push_back(item.id + "\x1f" + item.label + (item.enabled ? "1" : "0"));
        }
        if (menu_changed && labels != shown) {
            menu_changed(items, tooltip());
            shown = labels;
        }
        if (m_quit.load() || interrupted.load()) {
            break;
        }
        if (const std::optional<std::string> chosen = wait(sleep)) {
            choose(*chosen);
        }
    }
    stop();
    return 0;
}

//=============================================================================================================

void LauncherBackgroundService::choose(const std::string& id)
{
    if (id == "quit") {
        request_quit();
    } else if (id == "check") {
        check_now();
    } else if (id == "open" || id == "updates") {
        std::vector<std::string> arguments;
        if (!m_options.environment.autostart.root.empty()) {
            arguments = {"--root", utf8_from_path(m_options.environment.launcher.user_layout.components)};
        }
        if (m_options.open) {
            m_options.open(arguments);
        } else {
            std::ignore = start_detached_process(m_options.environment.program, arguments);
        }
    }
}

//=============================================================================================================

void LauncherBackgroundService::check_now()
{
    m_checkNow.store(true);
}

//=============================================================================================================

void LauncherBackgroundService::request_quit()
{
    m_quit.store(true);
}

//=============================================================================================================

bool LauncherBackgroundService::quit_requested() const noexcept
{
    return m_quit.load();
}

//=============================================================================================================

std::vector<BackgroundMenuItem> LauncherBackgroundService::menu() const
{
    const LauncherBackgroundState current = state();
    std::vector<BackgroundMenuItem> items;
    items.push_back(BackgroundMenuItem{"open", "Open MNE Launcher", true});
    if (current.updates.empty()) {
        items.push_back(BackgroundMenuItem{"updates", "MNE-CPP is up to date", false});
    } else if (current.downloaded.size() >= current.updates.size()) {
        items.push_back(BackgroundMenuItem{"updates", std::format("Updates ready to install ({})", current.updates.size()), true});
    } else {
        items.push_back(BackgroundMenuItem{"updates", std::format("Updates available ({})", current.updates.size()), true});
    }
    items.push_back(BackgroundMenuItem{"check", "Check for updates", true});
    if (current.gateway) {
        items.push_back(BackgroundMenuItem{"agents", "AI agents may use MNE-CPP apps", false});
    }
    items.push_back(BackgroundMenuItem{"", "", true});
    items.push_back(BackgroundMenuItem{"quit", "Quit", true});
    return items;
}

//=============================================================================================================

std::string LauncherBackgroundService::tooltip() const
{
    const LauncherBackgroundState current = state();
    if (current.updates.empty()) {
        return "MNE Launcher: MNE-CPP is up to date";
    }
    return std::format("MNE Launcher: {}", plural(current.updates.size(), "update available", "updates available"));
}

//=============================================================================================================

LauncherBackgroundState LauncherBackgroundService::state() const
{
    const std::lock_guard lock(m_stateMutex);
    return m_state;
}

//=============================================================================================================

bool LauncherBackgroundService::gateway_open() const
{
    return m_server != nullptr;
}

//=============================================================================================================

CommandRegistry& LauncherBackgroundService::registry() noexcept
{
    if (!m_registry) {
        m_registry = std::make_unique<CommandRegistry>();
    }
    return *m_registry;
}
