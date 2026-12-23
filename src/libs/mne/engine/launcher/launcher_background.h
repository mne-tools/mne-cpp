//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     launcher_background.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The background process of MNE Launcher as data: its settings, its schedule of update checks, the state
 *           it leaves in a file, the network it may use, and the launcher.background.* commands that switch it.
 *
 * T28.4, D63. One background process per person (on by default) checks for updates at most once a day, backing off
 * after a failure, downloads updates without installing them (not on a metered connection unless allowed), tells
 * through its tray icon, and hosts the launcher's side of the MCP gateway while agents are allowed. It writes what it
 * knows into \<state\>/background.json, which the window, mne_launcher and the commands read:
 *
 *     {"schema": "mne-cpp.launcher-background/1", "pid": 4711, "started": "2026-12-13T08:00:00Z",
 *      "schedule": {"last_check": "...", "next_check": "...", "failures": 0, "last_error": ""},
 *      "updates": ["mne_scan"], "downloaded": ["mne_scan", "runtime"], "installed": [],
 *      "network": {"online": true, "metered": false, "source": "unknown"}, "gateway": {"open": false, "port": 0}}
 *
 * The settings are in the section "launcher" of settings.json: "background" (default true), "background_downloads"
 * ("unmetered", the default, or "always") and "background_install" (default false: updates wait for the person);
 * an administrator's policy may decide "background".
 */

#ifndef ENGINE_LAUNCHER_BACKGROUND_H
#define ENGINE_LAUNCHER_BACKGROUND_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/error.h>
#include <mne/base/json.h>
#include <mne/engine/command_registry.h>
#include <mne/engine/engine_global.h>

#include "autostart.h"
#include "launcher.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Whether the computer is online and whether its connection costs by the byte.
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT NetworkState
{
    bool online = true;            /**< Whether it has a connection; unknown counts as online (a failed check tells). */
    bool metered = false;          /**< Whether the connection is metered (mobile data, a limit, roaming). */
    std::string source{"unknown"}; /**< Who said so: "windows", "networkmanager" or "unknown". */

    /** @return {"online", "metered", "source"}. @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @return The network as the platform reports it: Windows' connectivity hint (cost, data limit, roaming), Linux's
 *         NetworkManager (nmcli); elsewhere unknown (online, not metered).
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT NetworkState probe_network_state();

//=============================================================================================================
/**
 * @brief When the next update check is due: once a day after a check that worked, sooner after one that failed
 *        (15 minutes, doubled after each further failure, at most a day).
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT UpdateSchedule
{
    using Clock = std::chrono::system_clock;

    Clock::time_point last_check{}; /**< When the last check that worked was made; the epoch if none. */
    Clock::time_point next_check{}; /**< When the next check is due; the epoch if none was made (due at once). */
    int failures = 0;               /**< The failures since the last check that worked. */
    std::string last_error{};       /**< Why the last check failed; empty if it worked. */

    //=========================================================================================================
    /**
     * @param[in] now   The time.
     *
     * @return Whether a check is due at @\p now; also when the next check lies more than a day ahead (the clock was
     *         set back).
     *
     * @since 3.0.0
     */
    [[nodiscard]] bool due(Clock::time_point now) const noexcept;

    //=========================================================================================================
    /**
     * @param[in] now   The time.
     *
     * @return How long until the next check is due; zero if it is.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::chrono::milliseconds wait(Clock::time_point now) const noexcept;

    /** A check worked at @p now: the next one in a day. @param[in] now The time. @since 3.0.0 */
    void checked(Clock::time_point now) noexcept;

    //=========================================================================================================
    /**
     * A check failed at @p now (offline, the server, a refused manifest): the next one after the back-off.
     *
     * @param[in] now      The time.
     * @param[in] reason   Why.
     *
     * @since 3.0.0
     */
    void failed(Clock::time_point now, std::string reason);

    /** @return {"last_check", "next_check" (ISO 8601 UTC or ""), "failures", "last_error"}. @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;

    /** @param[in] json What to_json() wrote. @return The schedule. @since 3.0.0 */
    [[nodiscard]] static UpdateSchedule from_json(const JSONObject& json);
};

//=============================================================================================================
/**
 * @brief The person's settings of the background process (section "launcher" of settings.json).
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT LauncherBackgroundSettings
{
    bool enabled = true;                /**< "background": whether the background process runs (on by default). */
    bool managed = false;               /**< Whether the administrator's policy decides "background". */
    std::string downloads{"unmetered"}; /**< "background_downloads": "unmetered" or "always". */
    bool install = false;               /**< "background_install": install downloaded updates when nothing runs. */

    //=========================================================================================================
    /**
     * @param[in] settings   The person's settings.json.
     * @param[in] policies   The administrator's policy files.
     *
     * @return The settings; the policy wins for "background".
     *
     * @since 3.0.0
     */
    [[nodiscard]] static LauncherBackgroundSettings read(const std::filesystem::path& settings, std::span<const std::filesystem::path> policies);

    /** @param[in] network The network now. @return Whether updates may be downloaded on it. @since 3.0.0 */
    [[nodiscard]] bool may_download(const NetworkState& network) const noexcept;
};

//=============================================================================================================
/**
 * @brief What the background process knows, in \<state\>/background.json.
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT LauncherBackgroundState
{
    std::int64_t pid = 0;                  /**< The running process; 0 if none. */
    std::string started{};                 /**< When it started, ISO 8601 UTC. */
    UpdateSchedule schedule{};             /**< The update checks. */
    std::vector<std::string> updates{};    /**< Installed components with a newer version in the channel. */
    std::vector<std::string> downloaded{}; /**< Updates downloaded and checked, ready to install. */
    std::vector<std::string> installed{};  /**< Updates it installed itself (background_install). */
    NetworkState network{};                /**< The network at the last check. */
    bool gateway = false;                  /**< Whether agents reach the launcher through its control channel now. */
    std::uint16_t gateway_port = 0;        /**< The port of that channel; 0 if closed. */

    /** @param[in] layout The person's folders. @return \<state\>/background.json. @since 3.0.0 */
    [[nodiscard]] static std::filesystem::path file_of(const InstallLayout& layout);

    /** @param[in] file The state file. @return What it holds; the defaults if nothing. @since 3.0.0 */
    [[nodiscard]] static LauncherBackgroundState read(const std::filesystem::path& file);

    /** @param[in] file The state file. @return Whether it was written (atomically). @since 3.0.0 */
    Expected<void> write(const std::filesystem::path& file) const;

    /** @return Whether the process it names runs. @since 3.0.0 */
    [[nodiscard]] bool running() const noexcept;

    /** @return The JSON of the file (see the file's description). @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;

    /** @param[in] json What to_json() wrote. @return The state. @since 3.0.0 */
    [[nodiscard]] static LauncherBackgroundState from_json(const JSONObject& json);
};

//=============================================================================================================
/**
 * @brief The lock of the background process, \<state\>/background.lock, held for as long as the process lives: one
 *        background process per person and folder of records, however it was started (at login, by a window that
 *        closed, by hand). The operating system releases it when the process ends, also after a crash.
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT LauncherBackgroundLock
{
public:
    /** @param[in] layout The person's folders. @return \<state\>/background.lock. @since 3.0.0 */
    [[nodiscard]] static std::filesystem::path file_of(const InstallLayout& layout);

    //=========================================================================================================
    /**
     * Takes the lock unless another process holds it; the lock is not inherited by the programs this one starts.
     *
     * @param[in] file   The lock file (file_of()); its folder is made.
     *
     * @return The lock, held until it is destroyed; nullptr if another process holds it or the file cannot be made.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static std::unique_ptr<LauncherBackgroundLock> acquire(const std::filesystem::path& file);

    /** @param[in] file The lock file. @return Whether a process holds it now. @since 3.0.0 */
    [[nodiscard]] static bool held(const std::filesystem::path& file);

    ~LauncherBackgroundLock();
    LauncherBackgroundLock(const LauncherBackgroundLock&) = delete;
    LauncherBackgroundLock& operator=(const LauncherBackgroundLock&) = delete;
    LauncherBackgroundLock(LauncherBackgroundLock&&) = delete;
    LauncherBackgroundLock& operator=(LauncherBackgroundLock&&) = delete;

private:
    explicit LauncherBackgroundLock(std::intptr_t handle) noexcept;

    std::intptr_t m_handle; /**< The open lock file: a file descriptor, or a HANDLE on Windows. */
};

//=============================================================================================================
/**
 * @brief What switching the background process on and off needs: its files, its program, its registration at
 *        login and how to start and stop it (replaced in tests).
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT LauncherBackgroundControl
{
    std::filesystem::path state_file{};                                                                           /**< \<state\>/background.json of the person's layout. */
    std::filesystem::path settings_file{};                                                                        /**< settings.json; empty: user_settings_file(). */
    std::vector<std::filesystem::path> policy_files{};                                                            /**< The administrator's policy files that apply (policy_files()); empty: none. */
    AutostartOptions autostart{};                                                                                 /**< Where it is registered (a root in tests). */
    std::filesystem::path program{};                                                                              /**< The program of the process (mne_launcher_gui); empty: none. */
    std::vector<std::string> arguments{"--background"};                                                           /**< Its arguments. */
    std::function<Expected<std::int64_t>(const std::filesystem::path&, const std::vector<std::string>&)> start{}; /**< Starts it; empty: start_detached_process(). */
    std::function<bool(std::int64_t pid)> stop{};                                                                 /**< Asks it to end; empty: terminate_process() (SIGTERM, a clean stop). */
};

//=============================================================================================================
/**
 * @param[in] control   The process's files and registration.
 *
 * @return {"enabled", "managed", "running", "pid", "started", "autostart", "settings", "schedule", "updates",
 *         "downloaded", "installed", "network", "gateway"}.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT JSONObject background_status(const LauncherBackgroundControl& control);

//=============================================================================================================
/**
 * Switches the background process on: the setting, the registration at login and, with @p start_now, the process. A
 * dry run (AutostartOptions::dry_run) reports the registration and changes nothing.
 *
 * @param[in] control     The process's files and registration.
 * @param[in] start_now   Start it now unless it runs.
 *
 * @return background_status() with "started" (the new pid or 0), or managed (the policy keeps it off), no_program
 *         or failed.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT LauncherExpected<JSONObject> enable_background(const LauncherBackgroundControl& control, bool start_now);

//=============================================================================================================
/**
 * Switches the background process off: the setting, the registration at login, and the running process ends.
 *
 * @param[in] control   The process's files and registration.
 *
 * @return background_status() with "stopped" (the pid asked to end, or 0), or managed or failed.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT LauncherExpected<JSONObject> disable_background(const LauncherBackgroundControl& control);

//=============================================================================================================
/**
 * @param[in] control   The process's files and registration, shared by the commands.
 *
 * @return launcher.background.status, launcher.background.enable and launcher.background.disable.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::vector<CommandEntry> background_commands(std::shared_ptr<const LauncherBackgroundControl> control);

} // namespace mne

#endif // ENGINE_LAUNCHER_BACKGROUND_H
