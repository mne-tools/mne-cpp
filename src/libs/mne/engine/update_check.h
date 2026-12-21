//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     update_check.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    UpdateChecker: whether a newer MNE-CPP is available, from the channel's Updates.xml of the online
 *           installer or the latest GitHub release, never while a device is open or a recording runs.
 *
 * T17.3. An installation made by the installer, a .deb, an .rpm or an AppImage has resources/installation.json (how
 * it was installed, its channel and the repository of every channel); the installer's also has components.xml (the
 * installed versions). UpdateInstallation::detect() finds them above the running program. The feed of a check
 * (update_feed_url()) is the channel's Updates.xml of the online repository for an installation made by the installer
 * and for the preview and dev channels, and the latest GitHub release for every other installation on the stable
 * channel. The installer's installation compares the version of org.mnecpp.runtime in components.xml, every other the
 * version it was built as (or the "version" of installation.json).
 *
 * A check only reads one small file over HTTPS (with curl, a short timeout, the version in the User-Agent and nothing
 * else about the computer or its data); it never downloads or installs an update. Updating stays a person's action in
 * the maintenance tool, the package manager or the download page, which UpdateStatus::how_to_update names.
 *
 * Policy (UpdatePolicy::resolve()), the most authoritative first:
 * | Where | Key | Effect |
 * |---|---|---|
 * | policy.json of the administrator (policy_files()) | updates.check (bool) | false: no check at all, also not on request |
 * | | updates.channel ("stable", "preview", "dev") | The channel, whatever the person chose |
 * | | updates.pin (string, e.g. "3.0" or "3.0.2") | Only versions in the pin are offered |
 * | | updates.url (string) | A mirror of Updates.xml or of the release endpoint |
 * | | updates.interval_hours (number, at least 1) | Hours between two checks at startup (default 24) |
 * | the variable MNE_CPP_UPDATE_CHECK | 0, off, false, no | No check at startup (scripts, lab computers) |
 * | the variable CI | set | No check at startup (continuous integration) |
 * | settings.json of the person (user_settings_file()) | updates.check_at_startup (bool) | The switch of the preferences |
 * | | updates.channel | The channel the person follows (default: the installation's) |
 *
 * Default (D36): one check at startup for a program with a window (the frame starts it, a headless instance never
 * does), at most once a day (updates.last_check of settings.json), because a person should learn of fixes, and the
 * check is safe: it reads one file, never while a device is open or a recording runs (the lockout of the
 * application), shows nothing during acquisition and never changes the installation. On the stable channel a
 * pre-release is never offered.
 */

#ifndef ENGINE_UPDATE_CHECK_H
#define ENGINE_UPDATE_CHECK_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "engine_global.h"
#include <mne/base/error.h>
#include <mne/base/json.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <chrono>
#include <condition_variable>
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
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * The release channels of MNE-CPP: stable (tags v*), preview (weekly from staging), dev (every staging build).
 *
 * @since 3.0.0
 */
enum class UpdateChannel
{
    Stable,
    Preview,
    Dev
};

/** @param[in] channel   A channel. @return Its name: "stable", "preview" or "dev". @since 3.0.0 */
ENGINESHARED_EXPORT std::string_view update_channel_name(UpdateChannel channel) noexcept;

/** @param[in] name   "stable", "preview" or "dev". @return The channel, or nothing. @since 3.0.0 */
ENGINESHARED_EXPORT std::optional<UpdateChannel> parse_update_channel(std::string_view name) noexcept;

//=============================================================================================================
/**
 * Compares two versions. The release before the first '-' compares part by part as numbers, missing parts count as 0
 * ("3.0" equals "3.0.0"). A suffix after the first '-' that starts with a letter makes a pre-release, older than its
 * release ("3.0.0-rc.1" < "3.0.0", "3.0.0-beta.2" < "3.0.0-rc.1", as in SemVer); a suffix of digits is a build of the
 * installer's preview and dev channels, newer than its release ("3.0.0-202612110213" > "3.0.0", as the Qt Installer
 * Framework compares). A leading "v" and build metadata after '+' are ignored.
 *
 * @param[in] a     A version, e.g. "3.0.1".
 * @param[in] b     Another version.
 *
 * @return A negative number if @p a is older, 0 if they are equal, a positive number if @p a is newer.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT int compare_versions(std::string_view a, std::string_view b);

/** @param[in] version   A version. @return Whether it is a pre-release ("3.1.0-rc.1"; not "3.1.0-202612110213"). @since 3.0.0 */
ENGINESHARED_EXPORT bool is_prerelease(std::string_view version);

//=============================================================================================================
/**
 * @param[in] version   A version.
 * @param[in] pin       A pin, e.g. "3.0" (every 3.0.x) or "3.0.2"; empty: no pin.
 *
 * @return Whether @p version is within @p pin: its first release parts equal the pin's ("3.0.4" and "3.0.4-rc.1"
 *         are within "3.0"); a pin with a suffix admits only that version.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT bool version_within_pin(std::string_view version, std::string_view pin);

//=============================================================================================================
/**
 * How the running MNE-CPP was installed.
 *
 * @since 3.0.0
 */
enum class InstallationKind
{
    Installer, /**< The installer (online or offline); the maintenance tool updates it. */
    Portable,  /**< An archive unpacked by hand (.tar.gz, .zip) or a build; replaced by hand. */
    Package,   /**< A .deb or .rpm; the package manager updates it. */
    AppImage   /**< An AppImage; updated with its .zsync (AppImageUpdate). */
};

/** @param[in] kind   A kind. @return Its name: "installer", "portable", "package" or "appimage". @since 3.0.0 */
ENGINESHARED_EXPORT std::string_view installation_kind_name(InstallationKind kind) noexcept;

//=============================================================================================================
/**
 * @brief The installation a program runs from: how it was installed, its version and channel, and where updates are
 * looked for.
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT UpdateInstallation
{
    InstallationKind kind = InstallationKind::Portable;  /**< How it was installed. */
    std::filesystem::path root{};                        /**< The installation folder; empty if unknown. */
    std::string version{};                               /**< The installed version (components.xml of the installer, else the build's). */
    UpdateChannel channel = UpdateChannel::Stable;       /**< The channel it was installed from. */
    std::map<UpdateChannel, std::string> repositories{}; /**< The online repository of every channel (holding Updates.xml). */
    std::string releases_url{};                          /**< The latest release of the GitHub API (the stable feed outside the installer). */
    std::string release_notes_url{};                     /**< Where the channel's release notes are; empty: the GitHub releases. */
    std::filesystem::path maintenance_tool{};            /**< The maintenance tool; empty if there is none. */

    //=========================================================================================================
    /**
     * Finds the installation above @p program_dir: resources/installation.json (written by the installer, the
     * .deb, the .rpm and the AppImage: {"kind", "channel", "version", "repositories": {"stable", "preview", "dev"},
     * "releases", "release_notes"}, every key optional) and, for the installer, components.xml and the maintenance
     * tool. Without installation.json the build is portable (an AppImage if the variable APPIMAGE is set). A channel
     * without a repository gets MNE-CPP's (default_update_repository()).
     *
     * @param[in] build_version     The version the program was built as.
     * @param[in] program_dir       The folder of the running program (executable_dir()); the bin folder or a macOS
     *                              app bundle inside it.
     *
     * @return The installation.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static UpdateInstallation detect(std::string_view build_version, const std::filesystem::path& program_dir);

    /** @return {"kind", "root", "version", "channel", "repositories", "releases_url", "release_notes_url", "maintenance_tool"}. @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @brief Where the update policy is read from (UpdatePolicy::resolve()).
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT UpdatePolicySources
{
    std::filesystem::path settings_file{};             /**< The person's settings (user_settings_file()). */
    std::vector<std::filesystem::path> policy_files{}; /**< The administrator's policy files (policy_files()). */
    std::optional<std::string> check_variable{};       /**< The value of MNE_CPP_UPDATE_CHECK, if set. */
    bool continuous_integration = false;               /**< Whether the variable CI is set. */

    /** @return The sources of this process: user_settings_file(), policy_files() and the variables. @since 3.0.0 */
    [[nodiscard]] static UpdatePolicySources detect();
};

//=============================================================================================================
/**
 * @brief The update policy in effect: whether to check, at startup and on request, the pin and a mirror.
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT UpdatePolicy
{
    bool check_allowed = true;               /**< Whether checks are allowed at all; false only by the administrator. */
    bool check_at_startup = true;            /**< Whether the one check at startup runs. */
    std::optional<UpdateChannel> channel{};  /**< The channel to follow; nothing: the installation's. */
    bool channel_managed = false;            /**< Whether the administrator's policy decides the channel. */
    std::string pin{};                       /**< Only versions within the pin are offered; empty: none. */
    std::string url{};                       /**< A mirror replacing Updates.xml or the release endpoint; empty: none. */
    std::chrono::hours startup_interval{24}; /**< The least time between two checks at startup. */
    bool managed = false;                    /**< Whether an administrator or a variable decided check_at_startup. */
    std::string source = "default";          /**< What decided check_at_startup: "default", "settings", "policy", "MNE_CPP_UPDATE_CHECK" or "CI". */
    std::filesystem::path policy_file{};     /**< The policy file that applies, if any. */

    //=========================================================================================================
    /**
     * @param[in] sources   Where to read the policy.
     *
     * @return The policy in effect.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static UpdatePolicy resolve(const UpdatePolicySources& sources);

    /** @return {"check_allowed", "check_at_startup", "channel", "channel_managed", "pin", "url", "startup_interval_hours", "managed", "source", "policy_file"}. @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @param[in] channel   A channel.
 *
 * @return MNE-CPP's online repository of @p channel for this operating system, e.g.
 *         "https://mne-cpp.github.io/installer/stable/macos".
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::string default_update_repository(UpdateChannel channel);

//=============================================================================================================
/**
 * @param[in] installation  The installation.
 * @param[in] policy        The policy in effect.
 *
 * @return The channel a check follows: the administrator's, else the person's, else the installation's.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT UpdateChannel update_channel(const UpdateInstallation& installation, const UpdatePolicy& policy);

//=============================================================================================================
/**
 * @param[in] installation  The installation.
 * @param[in] policy        The policy in effect.
 *
 * @return The file a check reads: the policy's mirror; else the channel's Updates.xml for the installer and for the
 *         preview and dev channels; else (stable outside the installer) the latest GitHub release.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::string update_feed_url(const UpdateInstallation& installation, const UpdatePolicy& policy);

//=============================================================================================================
/**
 * Says why curl could not read or download a URL, in words for people: a file the server does not have (HTTP 404
 * or 410), another answer of the server, no network or an unknown name, no connection, no answer in time, a failed
 * secure connection; curl's own words only for anything else.
 *
 * @param[in] url         The URL.
 * @param[in] exit_code   curl's exit code.
 * @param[in] message     What curl wrote to its standard error, e.g. "curl: (22) The requested URL returned error: 404".
 *
 * @return The error: ErrorCode::NotFound for a file the server does not have, ErrorCode::Io otherwise.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT Error transfer_error(std::string_view url, int exit_code, std::string_view message);

//=============================================================================================================
/**
 * The states of an update check.
 *
 * @since 3.0.0
 */
enum class UpdateState
{
    NotChecked, /**< No check has run. */
    Checking,   /**< A check runs. */
    UpToDate,   /**< Nothing newer is available. */
    Available,  /**< A newer version is available. */
    Pinned,     /**< A newer version exists, but the policy's pin withholds it. */
    LockedOut,  /**< Not checked: a device is open or a recording runs. */
    Disabled,   /**< Not checked: the administrator's policy forbids it. */
    Failed      /**< The check failed (no network, no such file, not readable). */
};

/** @param[in] state   A state. @return Its name, e.g. "up_to_date", "available", "locked_out". @since 3.0.0 */
ENGINESHARED_EXPORT std::string_view update_state_name(UpdateState state) noexcept;

//=============================================================================================================
/**
 * @brief The outcome of the last update check.
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT UpdateStatus
{
    UpdateState state = UpdateState::NotChecked; /**< The state. */
    std::string installed_version{};             /**< The installed version. */
    std::string available_version{};             /**< The newest version of the channel; empty if unknown. */
    std::string release_date{};                  /**< Its release date, as published. */
    std::string release_notes{};                 /**< Its release notes, as published (text or Markdown). */
    std::string release_notes_url{};             /**< Where the release notes are. */
    std::string channel{};                       /**< The channel that was checked. */
    std::string source_url{};                    /**< The file that was read. */
    std::string message{};                       /**< What happened, for people and agents. */
    std::string checked_at{};                    /**< When the check ended (ISO 8601, UTC); empty before. */
    std::string how_to_update{};                 /**< What a person does to update: the maintenance tool, the package manager, ... */

    /** @return The status as JSON, with "state" by name. @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @brief Checks for a newer MNE-CPP: once at startup in the background, or on request; never while the
 * application's lockout says that a device is open or a recording runs.
 *
 * Thread-safe. The check runs the fetcher on a thread of its own; the destructor cancels it and waits.
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT UpdateChecker
{
public:
    /** Reads a URL (https, http or file) within a time limit, unless cancelled; returns its content. @since 3.0.0 */
    using Fetcher = std::function<Expected<std::string>(const std::string& url, std::chrono::milliseconds timeout, const std::function<bool()>& cancelled)>;

    /** Says why no update check may run now, e.g. "a recording runs"; empty if one may. Called from any thread. @since 3.0.0 */
    using Lockout = std::function<std::string()>;

    /** The current time; tests set their own. @since 3.0.0 */
    using Clock = std::function<std::chrono::system_clock::time_point()>;

    /** Called on the checking thread when a check ended, with its status. @since 3.0.0 */
    using Listener = std::function<void(const UpdateStatus& status)>;

    //=========================================================================================================
    /**
     * @param[in] installation  The installation (UpdateInstallation::detect()).
     * @param[in] sources       Where the policy is read; read again at every check, so changes apply at once.
     *
     * @since 3.0.0
     */
    UpdateChecker(UpdateInstallation installation, UpdatePolicySources sources);

    /** Cancels a running check and waits for it. */
    ~UpdateChecker();

    UpdateChecker(const UpdateChecker&) = delete;
    UpdateChecker& operator=(const UpdateChecker&) = delete;
    UpdateChecker(UpdateChecker&&) = delete;
    UpdateChecker& operator=(UpdateChecker&&) = delete;

    //=========================================================================================================
    /**
     * @param[in] build_version     The version the program was built as.
     *
     * @return A checker of the running program: UpdateInstallation::detect() above executable_dir() and
     *         UpdatePolicySources::detect().
     *
     * @since 3.0.0
     */
    [[nodiscard]] static std::shared_ptr<UpdateChecker> for_this_program(std::string_view build_version);

    /** @param[in] fetcher   How URLs are read; the default runs curl (curl_fetcher()). @since 3.0.0 */
    void set_fetcher(Fetcher fetcher);

    /**
     * @return A fetcher that runs curl (Windows 10 and later, macOS and Linux have it) with HTTPS, redirects, the
     *         timeout and the User-Agent "MNE-CPP/\<version\>"; it also reads file URLs.
     * @param[in] user_agent    The User-Agent, e.g. "MNE-CPP/3.0.0".
     *
     * @since 3.0.0
     */
    [[nodiscard]] static Fetcher curl_fetcher(std::string user_agent);

    /** @param[in] lockout   The application's acquisition lockout; null: never locked out. @since 3.0.0 */
    void set_lockout(Lockout lockout);

    /** @param[in] timeout   How long a check may take (default 10 s). @since 3.0.0 */
    void set_timeout(std::chrono::milliseconds timeout);

    /** @param[in] clock   The current time; null: the system clock. @since 3.0.0 */
    void set_clock(Clock clock);

    /** @param[in] listener   Called on the checking thread when a check ended; null: nobody. @since 3.0.0 */
    void set_listener(Listener listener);

    /** Cancels a running check and waits for it; no check starts afterwards. @since 3.0.0 */
    void stop();

    /** @return When the last check that read the feed began (updates.last_check of the settings); nothing if never. @since 3.0.0 */
    [[nodiscard]] std::optional<std::chrono::system_clock::time_point> last_check() const;

    /** @return The installation. @since 3.0.0 */
    [[nodiscard]] const UpdateInstallation& installation() const noexcept;

    /** @return The policy in effect now. @since 3.0.0 */
    [[nodiscard]] UpdatePolicy policy() const;

    /** @return Why no check may run now (the lockout's reason); empty if one may. @since 3.0.0 */
    [[nodiscard]] std::string locked_out() const;

    //=========================================================================================================
    /**
     * Switches the check at startup on or off in the person's settings (updates.check_at_startup).
     *
     * @param[in] enabled   Whether to check at startup.
     *
     * @return Nothing, or InvalidArgument (an administrator or a variable decides it) or the settings file's error.
     *
     * @since 3.0.0
     */
    Expected<void> set_check_at_startup(bool enabled);

    //=========================================================================================================
    /**
     * Chooses the channel to follow in the person's settings (updates.channel).
     *
     * @param[in] channel   The channel; nothing: the installation's.
     *
     * @return Nothing, or InvalidArgument (the administrator's policy decides the channel) or the settings file's error.
     *
     * @since 3.0.0
     */
    Expected<void> set_channel(std::optional<UpdateChannel> channel);

    //=========================================================================================================
    /**
     * Checks now and waits: refused while the lockout says no (LockedOut) and when the policy forbids checks
     * (Disabled); otherwise reads the channel's Updates.xml or the latest release and compares the versions.
     *
     * @return The status, also kept for status().
     *
     * @since 3.0.0
     */
    UpdateStatus check();

    //=========================================================================================================
    /**
     * Starts check() on a thread of its own, unless one runs.
     *
     * @return Whether a check was started.
     *
     * @since 3.0.0
     */
    bool start_check();

    //=========================================================================================================
    /**
     * The one check at startup: start_check() if the policy's check_at_startup is on, the last check is at least
     * the policy's startup_interval ago (a day by default) and the lockout allows it (a locked-out startup is
     * recorded as LockedOut, not retried). Only the first call of a checker does anything.
     *
     * @return Whether a check was started.
     *
     * @since 3.0.0
     */
    bool start_startup_check();

    /** @param[in] timeout   How long to wait. @return Whether no check runs (any more). @since 3.0.0 */
    bool wait(std::chrono::milliseconds timeout) const;

    /** @return The status of the last check. @since 3.0.0 */
    [[nodiscard]] UpdateStatus status() const;

    //=========================================================================================================
    /**
     * @return The status, the installation and the policy as JSON, with "show_notice": whether an application may
     *         show its update notice now (a newer version is available and no device is open nor a recording runs).
     *
     * @since 3.0.0
     */
    [[nodiscard]] JSONObject to_json() const;

private:
    void run_check();
    [[nodiscard]] UpdateStatus base_status() const;
    [[nodiscard]] std::chrono::system_clock::time_point now() const;

    UpdateInstallation m_installation;
    UpdatePolicySources m_sources;
    Fetcher m_fetcher;
    Lockout m_lockout;
    Clock m_clock;
    Listener m_listener;
    std::chrono::milliseconds m_timeout{10000};
    mutable std::mutex m_mutex;
    std::mutex m_settingsMutex;
    mutable std::condition_variable m_done;
    UpdateStatus m_status;
    bool m_running = false;
    bool m_startupDone = false;
    std::atomic<bool> m_cancelled{false};
    std::thread m_thread;
};

} // namespace mne

#endif // ENGINE_UPDATE_CHECK_H
