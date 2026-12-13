//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     autostart.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    LauncherAutostart: starts the background process of MNE Launcher when a person logs in, by the
 *           platform's own mechanism, for that person only.
 *
 * T28.4, D63. The background process is on by default; this registers it:
 *
 * | Platform | Mechanism | Where |
 * |---|---|---|
 * | macOS | a launch agent | ~/Library/LaunchAgents/org.mne-cpp.mne-launcher.plist (RunAtLoad, restarted only after a crash) |
 * | Linux | an XDG autostart entry | $XDG_CONFIG_HOME/autostart/org.mne-cpp.mne-launcher.desktop (~/.config/autostart) |
 * | Windows | the Run key | HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run, value "MNE Launcher" |
 *
 * XDG autostart rather than a systemd user unit: the process shows an icon in the tray, so it belongs to the graphical
 * session, which a systemd user unit does not wait for. The Run key rather than a scheduled task: it needs no
 * administrator rights and starts with the session. A root (tests) stands for the home folder: the files go below it
 * and the Run key into \<root\>/registry/HKCU-Run.json, so tests never touch the computer's login items; a dry run
 * reports what would change and writes nothing.
 */

#ifndef ENGINE_AUTOSTART_H
#define ENGINE_AUTOSTART_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/error.h>
#include <mne/base/json.h>
#include <mne/engine/engine_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * How a platform starts a program at login.
 *
 * @since 3.0.0
 */
enum class AutostartMechanism
{
    LaunchAgent,  /**< macOS: a property list in ~/Library/LaunchAgents. */
    XdgAutostart, /**< Linux: a desktop entry in $XDG_CONFIG_HOME/autostart. */
    RunKey        /**< Windows: a value of HKCU\\...\\CurrentVersion\\Run. */
};

/** @param[in] mechanism A mechanism. @return Its name: "launch_agent", "xdg_autostart" or "run_key". @since 3.0.0 */
ENGINESHARED_EXPORT std::string_view autostart_mechanism_name(AutostartMechanism mechanism) noexcept;

//=============================================================================================================
/**
 * @brief Where and how the registration is made.
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT AutostartOptions
{
    std::string platform{};         /**< "macos", "linux" or "windows"; empty: this computer's. */
    std::filesystem::path root{};   /**< A folder that stands for the home folder (tests); empty: the person's own places. */
    std::filesystem::path home{};   /**< The home folder; empty: HOME (USERPROFILE on Windows). Ignored with a root. */
    std::filesystem::path config{}; /**< Linux: $XDG_CONFIG_HOME; empty: from the environment, else \<home\>/.config. */
    bool dry_run = false;           /**< Report what would change; write nothing. */
};

//=============================================================================================================
/**
 * @brief The registration as it is (or would be after a dry run).
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT AutostartEntry
{
    AutostartMechanism mechanism = AutostartMechanism::LaunchAgent; /**< How. */
    std::filesystem::path location{};                               /**< The file (macOS, Linux, Windows with a root) or the key. */
    bool registered = false;                                        /**< Whether the program starts at login. */
    std::vector<std::string> command{};                             /**< The program and its arguments, as registered; empty if not. */
    bool changed = false;                                           /**< Whether the call changed it (or would, in a dry run). */
    bool dry_run = false;                                           /**< Whether nothing was written. */

    /** @return {"mechanism", "location", "registered", "command", "changed", "dry_run"}. @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @brief Registers and unregisters the background process of MNE Launcher at login, for the person only.
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT LauncherAutostart
{
public:
    static constexpr std::string_view kLabel = "org.mne-cpp.mne-launcher"; /**< The launch agent's label and the file names. */
    static constexpr std::string_view kRunValue = "MNE Launcher";          /**< The value of the Run key. */

    //=========================================================================================================
    /**
     * @param[in] options   Where and how.
     *
     * @since 3.0.0
     */
    explicit LauncherAutostart(AutostartOptions options = {});

    /** @return The mechanism of the platform. @since 3.0.0 */
    [[nodiscard]] AutostartMechanism mechanism() const noexcept;

    /** @return The file or key that holds the registration. @since 3.0.0 */
    [[nodiscard]] std::filesystem::path location() const;

    //=========================================================================================================
    /**
     * @return What is registered now: the program and arguments read back from the file or the key.
     *
     * @since 3.0.0
     */
    [[nodiscard]] AutostartEntry state() const;

    //=========================================================================================================
    /**
     * Registers @p program with @p arguments to start at login; an earlier registration is replaced.
     *
     * @param[in] program     The program, absolute.
     * @param[in] arguments   Its arguments, e.g. {"--background"}.
     *
     * @return The registration, or why it could not be written.
     *
     * @since 3.0.0
     */
    Expected<AutostartEntry> enable(const std::filesystem::path& program, const std::vector<std::string>& arguments);

    //=========================================================================================================
    /**
     * Removes the registration; nothing to remove is no error.
     *
     * @return The registration after, or why it could not be removed.
     *
     * @since 3.0.0
     */
    Expected<AutostartEntry> disable();

    //=========================================================================================================
    /**
     * @param[in] command   The program and its arguments.
     *
     * @return What enable() writes: the property list, the desktop entry or the value of the Run key.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::string content(const std::vector<std::string>& command) const;

    //=========================================================================================================
    /**
     * @param[in] text   What content() wrote, read back.
     *
     * @return The program and its arguments in it; empty if it names none.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<std::string> command_of(std::string_view text) const;

private:
    AutostartOptions m_options;
    AutostartMechanism m_mechanism = AutostartMechanism::LaunchAgent;
};

} // namespace mne

#endif // ENGINE_AUTOSTART_H
