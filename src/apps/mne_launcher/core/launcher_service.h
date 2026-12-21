//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     launcher_service.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    LauncherBackgroundService: MNE Launcher's background process - update checks at most once a day with a
 *           back-off, downloads staged for the person (not on a metered connection unless allowed), installs only of
 *           what does not run while MNE Scan does not acquire (if the person wants them), and the launcher's side of
 *           the MCP gateway while agents are allowed.
 *
 * T28.4, D63. mne_launcher_gui --background runs it with the tray icon of its backend: each step() does what is due
 * and says how long it may sleep; the program sleeps in the tray's wait() (or on a timer without a tray) for that
 * long, at most a heartbeat, so it uses no CPU while nothing is due. It ends cleanly on Quit, on SIGTERM and when the
 * person turns it off (the setting, read at every heartbeat).
 *
 * The gateway: while agents.allowed is true the process serves the launcher.* and launcher.background.* commands on
 * a control channel and writes the instance file of "mne_launcher", which mne_mcp finds, so agents reach MNE
 * Launcher (and through launcher.open the applications) with its window closed; while it is false the channel is
 * closed and the instance file gone.
 */

#ifndef MNE_LAUNCHER_SERVICE_H
#define MNE_LAUNCHER_SERVICE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "launcher_environment.h"

#include <mne/engine/engine.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief An entry of the background process's menu (its tray icon).
 *
 * @since 3.0.0
 */
struct BackgroundMenuItem
{
    std::string id{};    /**< "version", "open", "open.<application>", "updates", "update_all", "check", "self_update", "agents", "settings", "quit"; empty for a separator. */
    std::string label{}; /**< What it says. */
    bool enabled = true; /**< Whether it can be chosen. */
};

//=============================================================================================================
/**
 * @brief What the menu of MNE-CPP's icon in the menu bar or the tray shows, in the window and in the background
 *        process alike.
 *
 * @since 3.0.0
 */
struct LauncherMenuState
{
    std::string version{};                                           /**< This launcher's version. */
    std::vector<std::pair<std::string, std::string>> applications{}; /**< The installed applications to open: id and name, in the catalog's order. */
    std::size_t updates = 0;                                         /**< The components with an update, MNE Launcher itself not counted. */
    bool downloaded = false;                                         /**< Whether every one of them is downloaded already. */
    std::string self_update{};                                       /**< The newer version of MNE Launcher; empty if none. */
    bool agents = false;                                             /**< Whether AI agents reach MNE-CPP through the MCP gateway. */
    bool checked = false;                                            /**< Whether the channel's catalog was read: only then "up to date" is claimed (LA-003). @since 3.0.0 */
};

//=============================================================================================================
/**
 * The menu of MNE-CPP's icon: "MNE-CPP <version>", Open MNE-CPP, an entry to open each installed application,
 * the updates (Updates available (n) and Update all, up to date, or not checked yet), Check for updates, "Update
 * MNE-CPP to x.y and restart" when there is a newer launcher, the links of MNE-CPP ("link.<id>": website,
 * documentation, release notes, GitHub, report an issue, forum), Settings... and Quit.
 *
 * @param[in] state   What it shows.
 *
 * @return The entries, top to bottom.
 *
 * @since 3.0.0
 */
std::vector<BackgroundMenuItem> launcher_menu(const LauncherMenuState& state);

/** @param[in] state What the menu shows. @return The tooltip of the icon, e.g. "MNE-CPP: 2 updates available". @since 3.0.0 */
std::string launcher_tooltip(const LauncherMenuState& state);

//=============================================================================================================
/**
 * The window of MNE Launcher to start: of the installed version, with @p staged of the version an update staged (it
 * switches to it when it starts: "Update MNE-CPP to x.y and restart"); @p fallback for a launcher that is not
 * installed (a build).
 *
 * @param[in] launcher   The launcher.
 * @param[in] fallback   The program beside this one.
 * @param[in] staged     The version an update staged, if there is one.
 *
 * @return The program.
 *
 * @since 3.0.0
 */
std::filesystem::path launcher_program(const Launcher& launcher, const std::filesystem::path& fallback, bool staged);

//=============================================================================================================
/**
 * @brief MNE Launcher's background process, without its tray icon.
 *
 * @since 3.0.0
 */
class LauncherBackgroundService
{
public:
    using Clock = UpdateSchedule::Clock;
    using Wait = std::function<std::optional<std::string>(std::chrono::milliseconds timeout)>;

    /** What the service needs. */
    struct Options
    {
        LauncherEnvironment environment{};                            /**< Folders, files and programs. */
        std::shared_ptr<Launcher> launcher{};                         /**< The launcher; nullptr: one made of the environment. */
        std::function<NetworkState()> network{};                      /**< The network; empty: probe_network_state(). */
        std::function<Clock::time_point()> now{};                     /**< The time; empty: the system clock. */
        std::function<void(const std::vector<std::string>&)> open{};  /**< Opens the window; empty: starts the program. */
        std::chrono::milliseconds heartbeat{std::chrono::seconds(5)}; /**< The longest sleep: settings and stop are seen this often. */
        std::string version{};                                        /**< The version in the instance file. */
    };

    //=========================================================================================================
    /**
     * @param[in] options   What the service needs.
     *
     * @since 3.0.0
     */
    explicit LauncherBackgroundService(Options options);
    ~LauncherBackgroundService();
    LauncherBackgroundService(const LauncherBackgroundService&) = delete;
    LauncherBackgroundService& operator=(const LauncherBackgroundService&) = delete;
    LauncherBackgroundService(LauncherBackgroundService&&) = delete;
    LauncherBackgroundService& operator=(LauncherBackgroundService&&) = delete;

    //=========================================================================================================
    /**
     * Takes over: holds the lock of the person's records (LauncherBackgroundLock) and writes its process id into the
     * state file, unless another background process runs; once started, nothing more.
     *
     * @return Nothing, or "running" (another one runs) or "off" (the person or the policy turned it off).
     *
     * @since 3.0.0
     */
    LauncherExpected<void> start();

    /** Ends cleanly: closes the gateway and clears its process id from the state file. @since 3.0.0 */
    void stop();

    //=========================================================================================================
    /**
     * Does what is due now: sees the settings (turned off: quit), opens or closes the gateway after the consent,
     * checks for updates when the schedule says so and downloads or installs them.
     *
     * @return How long nothing is due (at most the heartbeat).
     *
     * @since 3.0.0
     */
    std::chrono::milliseconds step();

    //=========================================================================================================
    /**
     * Runs until it is asked to quit: start(), then step() and wait() for the time it returns, handling what is
     * chosen in the menu, then stop().
     *
     * @param[in] wait          Sleeps until an entry is chosen or the time is over (the tray icon's wait()).
     * @param[in] menu_changed  Called with the menu and tooltip whenever they change; may be empty.
     * @param[in] interrupted   Set by SIGTERM or SIGINT.
     *
     * @return The exit code: 0, or 1 if it could not start.
     *
     * @since 3.0.0
     */
    int run(const Wait& wait, const std::function<void(const std::vector<BackgroundMenuItem>&, const std::string&)>& menu_changed, const std::atomic<bool>& interrupted);

    //=========================================================================================================
    /**
     * Handles an entry of the menu (launcher_menu()): "open" and "updates" open the window, "settings" opens it on
     * its settings, "open.<id>" opens an application, "check" checks at the next step, "update_all" updates at the
     * next step what does not run, "self_update" updates MNE Launcher at the next step and restarts it (its window
     * opens with --restart and this process ends), "quit" ends the process (it starts again at the next login).
     *
     * @param[in] id   The entry.
     *
     * @since 3.0.0
     */
    void choose(const std::string& id);

    /** Checks for updates at the next step, whatever the schedule says. @since 3.0.0 */
    void check_now();

    /** Asks the process to end. @since 3.0.0 */
    void request_quit();

    /** @return Whether it was asked to end. @since 3.0.0 */
    [[nodiscard]] bool quit_requested() const noexcept;

    /** @return The menu of the tray icon. @since 3.0.0 */
    [[nodiscard]] std::vector<BackgroundMenuItem> menu() const;

    /** @return What the menu shows. @since 3.0.0 */
    [[nodiscard]] LauncherMenuState menu_state() const;

    /** @return The tooltip of the tray icon. @since 3.0.0 */
    [[nodiscard]] std::string tooltip() const;

    /** @return What it knows (also in its state file). @since 3.0.0 */
    [[nodiscard]] LauncherBackgroundState state() const;

    /** @return Whether agents reach the launcher through it now. @since 3.0.0 */
    [[nodiscard]] bool gateway_open() const;

    /** @return The registry the gateway serves. @since 3.0.0 */
    [[nodiscard]] CommandRegistry& registry() noexcept;

private:
    void check();
    void list_applications();
    void update_all();
    void update_self();
    void open_window(std::vector<std::string> arguments, bool staged = false);
    [[nodiscard]] std::vector<std::string> install_free(const std::vector<std::string>& ids, const LauncherTask& task);
    void update_gateway();
    void open_gateway();
    void close_gateway();
    void save();
    [[nodiscard]] Clock::time_point now() const;

    Options m_options;
    std::shared_ptr<Launcher> m_launcher;
    std::shared_ptr<std::mutex> m_turns = std::make_shared<std::mutex>();
    std::shared_ptr<LauncherBackgroundControl> m_control;
    std::unique_ptr<CommandRegistry> m_registry;
    std::unique_ptr<ControlServer> m_server;
    std::unique_ptr<LauncherBackgroundLock> m_lock; /**< One background process per person's records. */
    ApplicationInstance m_instance;
    mutable std::mutex m_stateMutex; /**< m_state. */
    LauncherBackgroundState m_state;
    std::atomic<bool> m_quit{false};
    std::atomic<bool> m_checkNow{false};
    std::atomic<bool> m_updateAll{false};
    std::atomic<bool> m_updateSelf{false};
    bool m_started = false;
    std::vector<std::pair<std::string, std::string>> m_applications; /**< The installed applications: id and name. */
    std::chrono::steady_clock::time_point m_listed{};                /**< When they were listed. */
    std::string m_selfVersion;                                       /**< The newer version of MNE Launcher; empty if none. */
};

} // namespace mne

#endif // MNE_LAUNCHER_SERVICE_H
