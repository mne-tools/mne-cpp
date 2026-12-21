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
#include <cstdio>
#include <cstdlib>
#include <filesystem>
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

constexpr const char* kSelf = "launcher"; // Launcher::kSelfId

/** With MNE_CPP_LAUNCHER_TRACE set, a line on stderr per step of the background process (diagnosis of a stall). */
void trace(const char* step)
{
    static const bool enabled = std::getenv("MNE_CPP_LAUNCHER_TRACE") != nullptr; // NOLINT(concurrency-mt-unsafe): read once
    if (enabled) {
        std::fputs(std::format("mne_launcher_gui: {} {}\n", format_iso8601(std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now())), step).c_str(), stderr);
        std::fflush(stderr);
    }
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::vector<BackgroundMenuItem> mne::launcher_menu(const LauncherMenuState& state)
{
    std::vector<BackgroundMenuItem> items;
    items.push_back(BackgroundMenuItem{"version", "MNE-CPP " + state.version, false});
    items.push_back(BackgroundMenuItem{"", "", true});
    items.push_back(BackgroundMenuItem{"open", "Open MNE-CPP", true});
    for (const auto& [id, name] : state.applications) {
        items.push_back(BackgroundMenuItem{"open." + id, name, true});
    }
    items.push_back(BackgroundMenuItem{"", "", true});
    if (state.updates == 0) {
        items.push_back(BackgroundMenuItem{"updates", state.checked ? "MNE-CPP is up to date" : "Updates not checked yet", false});
    } else {
        items.push_back(BackgroundMenuItem{"updates", std::format("{} ({})", state.downloaded ? "Updates ready to install" : "Updates available", state.updates), true});
        items.push_back(BackgroundMenuItem{"update_all", "Update all", true});
    }
    items.push_back(BackgroundMenuItem{"check", "Check for updates", true});
    if (!state.self_update.empty()) {
        items.push_back(BackgroundMenuItem{"self_update", std::format("Update MNE-CPP to {} and restart", state.self_update), true});
    }
    if (state.agents) {
        items.push_back(BackgroundMenuItem{"agents", "AI agents may use MNE-CPP apps", false});
    }
    // The pages of MNE-CPP, as in the Help menu of every application
    items.push_back(BackgroundMenuItem{"", "", true});
    for (const char* id : {"website", "documentation", "release_notes", "github", "report_issue", "forum"}) {
        if (const ProjectLink* link = find_project_link(id)) {
            items.push_back(BackgroundMenuItem{std::string("link.") + id, std::string(link->label) + (std::string_view(id) == "report_issue" ? "\xE2\x80\xA6" : " \xE2\x86\x97"), true});
        }
    }
    items.push_back(BackgroundMenuItem{"", "", true});
    items.push_back(BackgroundMenuItem{"settings", "Settings\xE2\x80\xA6", true});
    items.push_back(BackgroundMenuItem{"quit", "Quit", true});
    return items;
}

//=============================================================================================================

std::string mne::launcher_tooltip(const LauncherMenuState& state)
{
    if (!state.self_update.empty() && state.updates == 0) {
        return std::format("MNE-CPP: MNE-CPP {} is available", state.self_update);
    }
    if (state.updates == 0) {
        return state.checked ? "MNE-CPP: up to date" : "MNE-CPP";
    }
    return std::format("MNE-CPP: {}", plural(state.updates, "update available", "updates available"));
}

//=============================================================================================================

std::filesystem::path mne::launcher_program(const Launcher& launcher, const std::filesystem::path& fallback, bool staged)
{
    std::optional<InstalledComponent> self = launcher.find_installed(kSelf);
    if (!self || !self->managed()) {
        return fallback;
    }
    if (staged && !self->staged.empty() && !self->location.empty()) {
        self->location = self->location.parent_path() / path_from_utf8(self->staged);
    }
    std::filesystem::path program = launcher.program_path(*self);
    return program.empty() ? fallback : program;
}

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
    if (m_started) {
        return {};
    }
    if (!LauncherBackgroundSettings::read(m_control->settings_file, m_control->policy_files).enabled) {
        return refuse("off", "the background process of MNE-CPP is turned off (mne_launcher background on turns it on)");
    }
    const std::lock_guard lock(m_stateMutex);
    m_state = LauncherBackgroundState::read(m_control->state_file);
    if (m_state.pid != current_process_id() && m_state.running()) {
        return refuse("running", std::format("the background process of MNE-CPP runs already (pid {})", m_state.pid));
    }
    // The state file names the last process only: two started at once both find none, the lock lets one through
    m_lock = LauncherBackgroundLock::acquire(LauncherBackgroundLock::file_of(m_options.environment.launcher.user_layout));
    if (!m_lock) {
        return refuse("running", "another background process of MNE-CPP runs for these records");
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

void LauncherBackgroundService::list_applications()
{
    std::vector<InstalledComponent> found;
    {
        const std::scoped_lock turn(*m_turns);
        found = m_launcher->installed();
    }
    std::vector<std::pair<std::string, std::string>> applications;
    for (const InstalledComponent& component : found) {
        if (component.kind == ComponentKind::Application && component.id != kSelf) {
            applications.emplace_back(component.id, component.name.empty() ? component.id : component.name);
        }
    }
    std::ranges::sort(applications, [](const auto& a, const auto& b) { return to_lower(a.second) < to_lower(b.second); });
    const std::lock_guard lock(m_stateMutex);
    m_applications = std::move(applications);
    m_listed = std::chrono::steady_clock::now();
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
    m_lock.reset();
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
    trace("step: gateway");
    update_gateway();
    // The applications of the menu: what was installed or removed meanwhile shows within a minute
    if (std::chrono::steady_clock::now() - m_listed >= std::chrono::minutes(1)) {
        trace("step: applications");
        list_applications();
    }
    if (m_updateAll.exchange(false)) {
        update_all();
    }
    if (m_updateSelf.exchange(false)) {
        update_self();
        if (m_quit.load()) {
            return std::chrono::milliseconds{0};
        }
    }
    bool due = m_checkNow.exchange(false);
    {
        const std::lock_guard lock(m_stateMutex);
        due = due || m_state.schedule.due(now());
    }
    if (due) {
        trace("step: check");
        check();
        trace("step: checked");
    }
    const std::lock_guard lock(m_stateMutex);
    return std::clamp(m_state.schedule.wait(now()), std::chrono::milliseconds{1}, m_options.heartbeat);
}

//=============================================================================================================

void LauncherBackgroundService::check()
{
    const NetworkState network = m_options.network ? m_options.network() : probe_network_state();
    trace(network.online ? "check: online" : "check: offline");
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
        trace("check: manifest");
        status = m_launcher->status(true, task);
    }
    trace("check: status");
    if (status["manifest_error"].is_object()) {
        const std::lock_guard lock(m_stateMutex);
        m_state.schedule.failed(at, status["manifest_error"]["message"].to_std_string());
        std::ignore = m_state.write(m_control->state_file);
        return;
    }
    std::vector<std::string> updates;
    std::string selfVersion;
    for (const JSONValue& row : status["components"].to_array()) {
        if (row["installed"].is_object() && row["update_available"].to_bool()) {
            updates.push_back(row["id"].to_std_string());
            if (row["id"].to_string() == kSelf) {
                selfVersion = row["available"].to_std_string();
            }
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
            installed = install_free(downloaded, task);
        }
    }
    list_applications();
    const std::lock_guard lock(m_stateMutex);
    m_selfVersion = std::ranges::find(installed, kSelf) != installed.end() ? std::string() : selfVersion;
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

std::vector<std::string> LauncherBackgroundService::install_free(const std::vector<std::string>& ids, const LauncherTask& task)
{
    // Only what does not run, and nothing while MNE Scan acquires: the rest stays staged for later
    std::vector<std::string> installed;
    for (const std::string& id : ids) {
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
    return installed;
}

//=============================================================================================================

void LauncherBackgroundService::update_all()
{
    std::vector<std::string> ids;
    {
        const std::lock_guard lock(m_stateMutex);
        ids = m_state.updates;
    }
    // MNE Launcher has its own entry: it restarts
    std::erase(ids, std::string(kSelf));
    LauncherTask task;
    task.cancelled = [this]() {
        return m_quit.load();
    };
    std::vector<std::string> installed;
    {
        const std::scoped_lock turn(*m_turns);
        installed = install_free(ids, task);
    }
    list_applications();
    const std::lock_guard lock(m_stateMutex);
    for (const std::string& id : installed) {
        std::erase(m_state.updates, id);
        std::erase(m_state.downloaded, id);
    }
    m_state.installed.insert(m_state.installed.end(), installed.begin(), installed.end());
    std::ignore = m_state.write(m_control->state_file);
}

//=============================================================================================================

void LauncherBackgroundService::update_self()
{
    LauncherTask task;
    task.cancelled = [this]() {
        return m_quit.load();
    };
    LauncherExpected<JSONObject> updated;
    {
        const std::scoped_lock turn(*m_turns);
        updated = m_launcher->update({kSelf}, task);
    }
    if (!updated) {
        std::fputs(std::format("mne_launcher_gui: MNE-CPP was not updated: {}\n", updated.error().message).c_str(), stderr);
        return;
    }
    {
        const std::lock_guard lock(m_stateMutex);
        std::erase(m_state.updates, std::string(kSelf));
        std::erase(m_state.downloaded, std::string(kSelf));
        m_selfVersion.clear();
        std::ignore = m_state.write(m_control->state_file);
    }
    // The new version starts with its window (it switches to a staged version once this process has ended) and
    // owns the icon from then on; when its window closes, it starts the background process again
    open_window({"--restart"}, true);
    request_quit();
}

//=============================================================================================================

void LauncherBackgroundService::open_window(std::vector<std::string> arguments, bool staged)
{
    if (!m_options.environment.autostart.root.empty()) {
        arguments.insert(arguments.end(), {"--root", utf8_from_path(m_options.environment.launcher.user_layout.components)});
    }
    if (m_options.open) {
        m_options.open(arguments);
        return;
    }
    // The window of the launcher installed now (after an update its new version), else the one beside this program
    const std::filesystem::path program = launcher_program(*m_launcher, m_options.environment.program, staged);
    std::ignore = m_options.environment.start ? m_options.environment.start(program, arguments) : start_detached_process(program, arguments);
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
    } else if (id == "update_all") {
        m_updateAll.store(true);
    } else if (id == "self_update") {
        m_updateSelf.store(true);
    } else if (id == "open" || id == "updates") {
        open_window({});
    } else if (id == "settings") {
        open_window({"--settings"});
    } else if (id.starts_with("open.")) {
        const std::scoped_lock turn(*m_turns);
        if (auto opened = m_launcher->open(id.substr(5)); !opened) {
            std::fputs(std::format("mne_launcher_gui: {}\n", opened.error().message).c_str(), stderr);
        }
    } else if (id.starts_with("link.")) {
        // A page of MNE-CPP; a new issue says which MNE-CPP, as the window's Report an issue does
        std::string url;
        if (id == "link.report_issue") {
            DiagnosticFacts facts;
            facts.application = "MNE-CPP (menu bar)";
            facts.version = m_options.version;
            facts.commit = build_hash();
            facts.built = build_date_time();
            facts.platform = build_platform();
            facts.channel = std::string(launcher_channel_name(m_launcher->channel()));
            url = new_issue_url(facts);
        } else if (const ProjectLink* link = find_project_link(std::string_view(id).substr(5))) {
            url = std::string(link->url);
        }
        if (Expected<void> opened = open_web_page(url); !opened && opened.error().code != ErrorCode::Unsupported) {
            std::fputs(std::format("mne_launcher_gui: {}\n", opened.error().what()).c_str(), stderr);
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

LauncherMenuState LauncherBackgroundService::menu_state() const
{
    const std::lock_guard lock(m_stateMutex);
    LauncherMenuState menu;
    menu.version = m_options.version;
    menu.applications = m_applications;
    menu.downloaded = true;
    for (const std::string& id : m_state.updates) {
        if (id != kSelf) {
            ++menu.updates;
            menu.downloaded = menu.downloaded && std::ranges::find(m_state.downloaded, id) != m_state.downloaded.end();
        }
    }
    menu.self_update = m_selfVersion;
    menu.agents = m_state.gateway;
    menu.checked = m_state.schedule.last_check.time_since_epoch().count() != 0 && m_state.schedule.last_error.empty();
    return menu;
}

//=============================================================================================================

std::vector<BackgroundMenuItem> LauncherBackgroundService::menu() const
{
    return launcher_menu(menu_state());
}

//=============================================================================================================

std::string LauncherBackgroundService::tooltip() const
{
    return launcher_tooltip(menu_state());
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
