//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     launcher_session.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    LauncherSession: the launcher, its catalog and the person's choices around it.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "launcher_session.h"

#include <mne/base/base.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <format>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

LauncherSession::LauncherSession(LauncherEnvironment environment, std::shared_ptr<Launcher> launcher)
: m_environment(std::move(environment))
, m_launcher(launcher ? std::move(launcher) : std::make_shared<Launcher>(m_environment.launcher))
, m_background(std::make_shared<const LauncherBackgroundControl>(m_environment.background()))
{
    m_worker = std::thread([this]() { work(); });
}

//=============================================================================================================

LauncherSession::~LauncherSession()
{
    close();
    {
        const std::lock_guard lock(m_refreshMutex);
        m_stop = true;
    }
    m_refreshWake.notify_all();
    if (m_worker.joinable()) {
        m_worker.join();
    }
    *m_alive = false;
}

//=============================================================================================================

void LauncherSession::set_post(Post post)
{
    const std::lock_guard lock(m_postMutex);
    m_post = std::move(post);
    m_closed = false;
}

//=============================================================================================================

void LauncherSession::close()
{
    const std::lock_guard lock(m_postMutex);
    m_post = {};
    m_closed = true;
}

//=============================================================================================================

const std::shared_ptr<Launcher>& LauncherSession::launcher() const noexcept
{
    return m_launcher;
}

//=============================================================================================================

const std::shared_ptr<std::mutex>& LauncherSession::turns() const noexcept
{
    return m_turns;
}

//=============================================================================================================

const LauncherEnvironment& LauncherSession::environment() const noexcept
{
    return m_environment;
}

//=============================================================================================================

LauncherCatalog& LauncherSession::catalog() noexcept
{
    return m_catalog;
}

//=============================================================================================================

const LauncherCatalog& LauncherSession::catalog() const noexcept
{
    return m_catalog;
}

//=============================================================================================================

void LauncherSession::post(std::function<void()> task)
{
    // A task posted while the session goes is dropped
    auto guarded = [alive = std::weak_ptr<bool>(m_alive), task = std::move(task)]() {
        if (const auto living = alive.lock(); living && *living) {
            task();
        }
    };
    Post poster;
    {
        const std::lock_guard lock(m_postMutex);
        if (m_closed) {
            return;
        }
        poster = m_post;
    }
    if (poster) {
        poster(std::move(guarded));
    } else {
        guarded();
    }
}

//=============================================================================================================

void LauncherSession::notify(Change change)
{
    // A listener may remove itself
    const std::map<int, Listener> listeners = m_listeners;
    for (const auto& [id, listener] : listeners) {
        listener(change);
    }
}

//=============================================================================================================

void LauncherSession::refresh(bool online)
{
    {
        const std::lock_guard lock(m_refreshMutex);
        m_refreshAsked = true;
        m_refreshOnline = m_refreshOnline || online;
    }
    m_refreshWake.notify_all();
}

//=============================================================================================================

void LauncherSession::refresh_now(bool online)
{
    JSONObject status;
    {
        const std::scoped_lock lock(*m_turns);
        status = m_launcher->status(online);
    }
    m_catalog.set_status(status);
    notify(Change::Catalog);
}

//=============================================================================================================

bool LauncherSession::refreshing() const
{
    const std::lock_guard lock(m_refreshMutex);
    return m_refreshAsked || m_refreshRunning;
}

//=============================================================================================================

void LauncherSession::work()
{
    std::unique_lock lock(m_refreshMutex);
    while (true) {
        m_refreshWake.wait(lock, [this]() { return m_stop || m_refreshAsked; });
        if (m_stop) {
            return;
        }
        const bool online = m_refreshOnline;
        m_refreshAsked = false;
        m_refreshOnline = false;
        m_refreshRunning = true;
        lock.unlock();
        LauncherTask task;
        task.cancelled = [this]() {
            const std::lock_guard stopping(m_refreshMutex);
            return m_stop;
        };
        JSONObject status;
        {
            const std::scoped_lock turn(*m_turns);
            status = m_launcher->status(online, task);
        }
        post([this, status = std::move(status)]() {
            m_catalog.set_status(status);
            notify(Change::Catalog);
        });
        lock.lock();
        m_refreshRunning = false;
    }
}

//=============================================================================================================

LauncherTask LauncherSession::task_for(const std::string& job, const std::vector<std::string>& ids)
{
    post([this, job, ids]() {
        m_catalog.begin(ids, job);
        notify(Change::Progress);
    });
    auto flag = std::make_shared<std::atomic<bool>>(false);
    {
        const std::lock_guard lock(m_cancelMutex);
        m_cancels[job] = flag;
    }
    LauncherTask task;
    task.cancelled = [flag]() {
        return flag->load();
    };
    // Downloads report every block: a change of the stage or of a percent is passed on
    auto last = std::make_shared<std::pair<std::string, int>>();
    task.progress = [this, last](const LauncherProgress& progress) {
        const double fraction = progress.total > 0 ? static_cast<double>(std::min(progress.done, progress.total)) / static_cast<double>(progress.total) : -1.0;
        const int percent = fraction < 0.0 ? -1 : static_cast<int>(std::floor(fraction * 100.0));
        const std::string key = progress.component + "/" + progress.stage;
        if (last->first == key && last->second == percent) {
            return;
        }
        *last = {key, percent};
        post([this, progress, fraction]() {
            m_catalog.progress(progress.component, progress.stage, fraction, progress.message);
            notify(Change::Progress);
        });
    };
    return task;
}

//=============================================================================================================

void LauncherSession::cancel(const std::string& job)
{
    const std::lock_guard lock(m_cancelMutex);
    if (const auto found = m_cancels.find(job); found != m_cancels.end()) {
        found->second->store(true);
    }
}

//=============================================================================================================

std::string LauncherSession::next_job()
{
    const std::lock_guard lock(m_cancelMutex);
    return std::format("launcher-{}", m_nextJob++);
}

//=============================================================================================================

void LauncherSession::job_ended(const std::string& job, const std::string& command, const CommandOutcome& outcome)
{
    {
        const std::lock_guard lock(m_cancelMutex);
        m_cancels.erase(job);
    }
    // The catalog shows the change before the job is reported done: an agent that waited for it sees it at once
    JSONObject status;
    {
        const std::scoped_lock turn(*m_turns);
        status = m_launcher->status(false);
    }
    post([this, job, command, outcome, status = std::move(status)]() {
        m_catalog.end(job);
        m_catalog.set_status(status);
        notify(Change::Catalog);
        if (m_jobListener) {
            m_jobListener(command, outcome);
        }
    });
}

//=============================================================================================================

void LauncherSession::set_job_listener(std::function<void(const std::string& command, const CommandOutcome& outcome)> listener)
{
    m_jobListener = std::move(listener);
}

//=============================================================================================================

AgentConsent LauncherSession::agents() const
{
    const std::vector<std::filesystem::path> policies = m_environment.policies();
    return read_agent_consent(m_environment.settings(), policies);
}

//=============================================================================================================

bool LauncherSession::remembered_grant(std::string_view program) const
{
    return read_remembered_grant(m_environment.settings(), program);
}

//=============================================================================================================

Expected<void> LauncherSession::set_remembered_grant(std::string_view program, bool always)
{
    if (Expected<void> written = write_remembered_grant(m_environment.settings(), program, always); !written) {
        return written;
    }
    notify(Change::Consent);
    return {};
}

//=============================================================================================================

Expected<void> LauncherSession::set_agents(bool allowed)
{
    const std::vector<std::filesystem::path> policies = m_environment.policies();
    if (Expected<void> written = write_agent_consent(allowed, m_environment.settings(), policies); !written) {
        return written;
    }
    if (!allowed) {
        // Off takes the entries MNE-CPP wrote out of every client again
        for (const McpClient client : mcp_clients()) {
            std::ignore = remove_mcp_client_entry(client, m_environment.clients);
        }
    }
    notify(Change::Consent);
    return {};
}

//=============================================================================================================

std::vector<McpClientState> LauncherSession::clients() const
{
    std::vector<McpClientState> states;
    for (const McpClient client : mcp_clients()) {
        states.push_back(mcp_client_state(client, m_environment.clients));
    }
    return states;
}

//=============================================================================================================

Expected<McpClientEdit> LauncherSession::add_to_client(McpClient client)
{
    if (!agents().allowed.value_or(false)) {
        return fail(ErrorCode::InvalidArgument, "AI agents may not use MNE-CPP apps yet: switch them on first");
    }
    const McpServerCommand command{.command = utf8_from_path(m_environment.gateway), .args = {}};
    Expected<McpClientEdit> edit = add_mcp_client_entry(client, m_environment.clients, command);
    notify(Change::Consent);
    return edit;
}

//=============================================================================================================

Expected<McpClientEdit> LauncherSession::remove_from_client(McpClient client)
{
    Expected<McpClientEdit> edit = remove_mcp_client_entry(client, m_environment.clients);
    notify(Change::Consent);
    return edit;
}

//=============================================================================================================

const std::shared_ptr<const LauncherBackgroundControl>& LauncherSession::background() const noexcept
{
    return m_background;
}

//=============================================================================================================

JSONObject LauncherSession::background_status() const
{
    return mne::background_status(*m_background);
}

//=============================================================================================================

Expected<void> LauncherSession::set_background_setting(std::string_view key, const JSONValue& value)
{
    if (key != "background_downloads" && key != "background_install") {
        return fail(ErrorCode::InvalidArgument, "no setting {} of the background process", key);
    }
    Expected<void> written = write_setting(m_environment.settings(), "launcher", key, value);
    notify(Change::Background);
    return written;
}

//=============================================================================================================

void LauncherSession::changed(Change change)
{
    notify(change);
}

//=============================================================================================================

int LauncherSession::add_listener(Listener listener)
{
    const int id = m_nextListener++;
    m_listeners.emplace(id, std::move(listener));
    return id;
}

//=============================================================================================================

void LauncherSession::remove_listener(int id)
{
    m_listeners.erase(id);
}
