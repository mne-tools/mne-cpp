//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     launcher_session.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    LauncherSession: what MNE Launcher's window works on - the launcher and its catalog, refreshed on a
 *           thread of its own, the progress of its jobs, the agent consent, the MCP clients and the background process.
 */

#ifndef MNE_LAUNCHER_SESSION_H
#define MNE_LAUNCHER_SESSION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "launcher_catalog.h"
#include "launcher_environment.h"

#include <mne/engine/engine.h>
#include <mne/engine/mcp_clients.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The launcher, its catalog and the person's choices around it, for MNE Launcher's window.
 *
 * The launcher is used by one caller at a time (the turns of launcher_commands()); a refresh waits for its turn on a
 * thread of its own and hands the status to the window's thread through the post function, so the window never waits
 * for a job or the network.
 *
 * @since 3.0.0
 */
class LauncherSession
{
public:
    /** What changed. */
    enum class Change
    {
        Catalog,   /**< The components, the channel or the manifest. */
        Progress,  /**< The progress of a job. */
        Consent,   /**< The agent consent or an MCP client's entry. */
        Background /**< The background process or its settings. */
    };

    using Post = std::function<void(std::function<void()>)>;
    using Listener = std::function<void(Change change)>;

    //=========================================================================================================
    /**
     * @param[in] environment   The folders, files and programs.
     * @param[in] launcher      The launcher; nullptr: one made of the environment.
     *
     * @since 3.0.0
     */
    explicit LauncherSession(LauncherEnvironment environment, std::shared_ptr<Launcher> launcher = nullptr);
    ~LauncherSession();
    LauncherSession(const LauncherSession&) = delete;
    LauncherSession& operator=(const LauncherSession&) = delete;
    LauncherSession(LauncherSession&&) = delete;
    LauncherSession& operator=(LauncherSession&&) = delete;

    /** @param[in] post Runs a task on the window's thread; empty: at once on the calling thread. @since 3.0.0 */
    void set_post(Post post);

    /** Drops what is posted from now on: the window and its thread go before the session. @since 3.0.0 */
    void close();

    /** @return The launcher. @since 3.0.0 */
    [[nodiscard]] const std::shared_ptr<Launcher>& launcher() const noexcept;

    /** @return The turns the launcher.* commands take (launcher_commands()). @since 3.0.0 */
    [[nodiscard]] const std::shared_ptr<std::mutex>& turns() const noexcept;

    /** @return The folders, files and programs. @since 3.0.0 */
    [[nodiscard]] const LauncherEnvironment& environment() const noexcept;

    /** @return The catalog. @since 3.0.0 */
    [[nodiscard]] LauncherCatalog& catalog() noexcept;

    /** @return The catalog. @since 3.0.0 */
    [[nodiscard]] const LauncherCatalog& catalog() const noexcept;

    //=========================================================================================================
    /**
     * Reads the status again on the session's thread when the launcher is free and hands it to the catalog on the
     * window's thread.
     *
     * @param[in] online   Fetch the manifest too.
     *
     * @since 3.0.0
     */
    void refresh(bool online = false);

    /** Reads the status now, on this thread (waits for a running job); the catalog is changed at once. @param[in] online Fetch the manifest. @since 3.0.0 */
    void refresh_now(bool online = false);

    /** @return Whether a refresh is asked for or under way. @since 3.0.0 */
    [[nodiscard]] bool refreshing() const;

    //=========================================================================================================
    /**
     * @param[in] job   The job changing components.
     * @param[in] ids   Those it was asked to change.
     *
     * @return The task of the job: its progress goes to the catalog on the window's thread.
     *
     * @since 3.0.0
     */
    [[nodiscard]] LauncherTask task_for(const std::string& job, const std::vector<std::string>& ids);

    /** @param[in] job A job of task_for(): it stops at its next step (a download resumes next time). @since 3.0.0 */
    void cancel(const std::string& job);

    /** @return A new id for a job of task_for(), e.g. "launcher-3". @since 3.0.0 */
    [[nodiscard]] std::string next_job();

    //=========================================================================================================
    /**
     * A job ended, on any thread: on the window's thread its components are free again, the job's listener hears of
     * it and the status is read again.
     *
     * @param[in] job       The job (task_for()).
     * @param[in] command   Its command, e.g. "launcher.install".
     * @param[in] outcome   Its result or error.
     *
     * @since 3.0.0
     */
    void job_ended(const std::string& job, const std::string& command, const CommandOutcome& outcome);

    /** @param[in] listener Hears of every job that ended, on the window's thread. @since 3.0.0 */
    void set_job_listener(std::function<void(const std::string& command, const CommandOutcome& outcome)> listener);

    //=========================================================================================================
    /** @return The agent consent (agents.allowed of settings.json, or the policy's). @since 3.0.0 */
    [[nodiscard]] AgentConsent agents() const;

    //=========================================================================================================
    /**
     * Lets AI agents use MNE-CPP apps, or not; off also removes the server "mne" from every MCP client. Only a person
     * calls this (the switch of the settings), never a command of the registry.
     *
     * @param[in] allowed   On or off.
     *
     * @return Nothing, or why it cannot be changed (the policy decides it).
     *
     * @since 3.0.0
     */
    Expected<void> set_agents(bool allowed);

    //=========================================================================================================
    /**
     * @param[in] program   An application's program name, e.g. "mne_browse".
     *
     * @return Whether the operator always lets agents act in it (agents.act.<program> of settings.json, D67).
     *
     * @since 3.0.0
     */
    [[nodiscard]] bool remembered_grant(std::string_view program) const;

    //=========================================================================================================
    /**
     * Always lets agents act in an application, or no longer: every new instance starts with the grant, except for
     * stimulation. Only a person calls this (the switches of the settings), never a command of the registry; the
     * consent switch and the policy still come first.
     *
     * @param[in] program   An application's program name, e.g. "mne_browse".
     * @param[in] always    Remember the grant or forget it.
     *
     * @return Nothing, or why the settings cannot be written.
     *
     * @since 3.0.0
     */
    Expected<void> set_remembered_grant(std::string_view program, bool always);

    /** @return The MCP clients with whether they are there and have the server "mne". @since 3.0.0 */
    [[nodiscard]] std::vector<McpClientState> clients() const;

    //=========================================================================================================
    /**
     * Writes the server "mne" (mne_mcp next to the launcher) into an MCP client's configuration; refused while agents
     * are off.
     *
     * @param[in] client   The client.
     *
     * @return The change, or why not.
     *
     * @since 3.0.0
     */
    Expected<McpClientEdit> add_to_client(McpClient client);

    /** @param[in] client The client. @return The removal, or why not. @since 3.0.0 */
    Expected<McpClientEdit> remove_from_client(McpClient client);

    //=========================================================================================================
    /** @return What switches the background process. @since 3.0.0 */
    [[nodiscard]] const std::shared_ptr<const LauncherBackgroundControl>& background() const noexcept;

    /** @return background_status(). @since 3.0.0 */
    [[nodiscard]] JSONObject background_status() const;

    //=========================================================================================================
    /**
     * Sets a setting of the background process in settings.json: "background_downloads" ("always" or "unmetered")
     * or "background_install" (true or false).
     *
     * @param[in] key     The key.
     * @param[in] value   The value.
     *
     * @return Nothing, or why it was not written.
     *
     * @since 3.0.0
     */
    Expected<void> set_background_setting(std::string_view key, const JSONValue& value);

    /** @param[in] change What changed outside the session (a command switched the background process, the view). @since 3.0.0 */
    void changed(Change change);

    //=========================================================================================================
    /** @param[in] listener Called on the window's thread after a change. @return Its id. @since 3.0.0 */
    int add_listener(Listener listener);

    /** @param[in] id The id of a listener. @since 3.0.0 */
    void remove_listener(int id);

private:
    void notify(Change change);
    void post(std::function<void()> task);
    void work();

    LauncherEnvironment m_environment;
    std::shared_ptr<Launcher> m_launcher;
    std::shared_ptr<std::mutex> m_turns = std::make_shared<std::mutex>();
    std::shared_ptr<const LauncherBackgroundControl> m_background;
    LauncherCatalog m_catalog;
    std::mutex m_postMutex; /**< m_post and m_closed. */
    Post m_post;
    bool m_closed = false;
    std::map<int, Listener> m_listeners;
    int m_nextListener = 1;
    std::function<void(const std::string&, const CommandOutcome&)> m_jobListener;
    std::mutex m_cancelMutex; /**< m_cancels and m_nextJob. */
    std::map<std::string, std::shared_ptr<std::atomic<bool>>> m_cancels;
    int m_nextJob = 1;

    mutable std::mutex m_refreshMutex; /**< The members of the refresh below. */
    std::condition_variable m_refreshWake;
    bool m_refreshAsked = false;
    bool m_refreshOnline = false;
    bool m_refreshRunning = false;
    bool m_stop = false;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
    std::thread m_worker;
};

} // namespace mne

#endif // MNE_LAUNCHER_SESSION_H
