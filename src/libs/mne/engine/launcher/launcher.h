//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     launcher.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Launcher: installs, updates, removes, repairs and rolls back the components of MNE-CPP from a signed
 *           manifest, finds what native packages installed, and updates itself (MNE Launcher's core).
 *
 * T28.1, D63. The core of MNE Launcher, shared by the headless mne_launcher, the registry commands launcher.* and
 * the launcher window (T28.3):
 *
 * - **Manifest.** The channel's manifest.json and its signature are fetched (https through the system's curl, as
 *   UpdateChecker does; file URLs and paths directly), the signature is checked against the trusted keys before the
 *   manifest is parsed, and a manifest with a lower serial than the last verified one of the channel is refused
 *   (replay). The last verified manifest is kept, so status works offline.
 * - **Install and update.** Dependencies first; the archive is downloaded into \<state\>/downloads/\<sha256\>.part,
 *   resumed with an HTTP range after an interruption, and kept only if its size and SHA-256 (and its signature, if
 *   it has one) match; it is unpacked into a staging folder beside the version folders, the exports of the
 *   dependencies are linked in, every file is hashed for repair, and only then is the staging folder renamed to the
 *   version folder and the record component.json replaced at once (the switch); the version before stays for
 *   rollback, older ones are removed.
 * - **Never while it runs.** A component whose program runs (an instance file of an application on the shared
 *   frame, or any process whose executable lies in its folder) is not replaced, removed or rolled back, and nothing
 *   is changed while MNE Scan has a device open (the acquisition lockout of T17.3): the operation waits up to
 *   LauncherTask::wait and then refuses with "application_running" or "locked_out".
 * - **Scopes.** For the person (default) or for everyone (administrator rights): an operation on a folder this
 *   process cannot write goes to the elevation hand-off (set_elevation(); without one it fails with
 *   "elevation_required"). Each component's scope is remembered in its record.
 * - **Discovery.** Suites installed by the native packages (installation.json of the .deb, .rpm, AppImage and
 *   installer), app bundles in /Applications and suites unpacked by hand in the known places are adopted: they show
 *   as installed, and an update installs a copy managed by the launcher beside them.
 * - **Self-update.** The component "launcher" that holds the running launcher is staged, not switched; the next
 *   start switches it (apply_staged_update()).
 *
 * Errors are LauncherError with stable codes for programs and the CLI's exit codes: not_found, not_installed,
 * no_archive, manifest_unavailable, manifest_invalid, signature_invalid, stale_manifest, download_failed,
 * checksum_mismatch, application_running, locked_out, busy, elevation_required, required_by,
 * dependency_unavailable, launcher_too_old, nothing_to_roll_back, not_managed, cancelled, failed.
 */

#ifndef ENGINE_LAUNCHER_H
#define ENGINE_LAUNCHER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/error.h>
#include <mne/base/json.h>
#include <mne/engine/engine_global.h>
#include "component_manifest.h"
#include "install_layout.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class HumanConsent;

//=============================================================================================================
/**
 * @brief Why a launcher operation failed: a stable code, a message and a hint for people and agents, and details.
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT LauncherError
{
    std::string code{};    /**< Stable code, e.g. "checksum_mismatch", "application_running". */
    std::string message{}; /**< What went wrong. */
    std::string hint{};    /**< What to do about it; empty if nothing helps. */
    JSONObject details{};  /**< More for programs, e.g. {"running": [...]}. */

    /** @return {"code", "message", "hint", "details"}. @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;
};

/** @brief A result or a LauncherError. @since 3.0.0 */
template<typename T>
using LauncherExpected = std::expected<T, LauncherError>;

//=============================================================================================================
/**
 * @brief Where a long launcher operation is, for a progress bar.
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT LauncherProgress
{
    std::string component{}; /**< The component worked on. */
    std::string stage{};     /**< "wait", "download", "verify", "unpack", "switch" or "remove". */
    std::uint64_t done = 0;  /**< Bytes done (download, unpack). */
    std::uint64_t total = 0; /**< Bytes in all; 0 if unknown. */
    std::string message{};   /**< What happens, for people. */
};

//=============================================================================================================
/**
 * @brief How a long operation reports, is cancelled and waits for running programs.
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT LauncherTask
{
    std::function<void(const LauncherProgress&)> progress{}; /**< Receives the progress; may be empty. */
    std::function<bool()> cancelled{};                       /**< True cancels; a download resumes next time. May be empty. */
    std::chrono::milliseconds wait{0};                       /**< How long to wait for programs to close and an acquisition to end. */
};

//=============================================================================================================
/**
 * @brief A version of a component in its folder.
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT InstalledVersion
{
    std::string version{};                           /**< The version. */
    std::string installed_at{};                      /**< When, ISO 8601 UTC. */
    std::string sha256{};                            /**< The SHA-256 of the archive it came from. */
    std::uint64_t size = 0;                          /**< The size of that archive. */
    std::string url{};                               /**< Where the archive came from (repair downloads it again). */
    std::vector<ComponentDependency> dependencies{}; /**< The versions of the components it was installed with. */
};

//=============================================================================================================
/**
 * @brief A component on this computer: installed by the launcher (origin "launcher") or adopted from a native
 * package or a copy unpacked by hand.
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT InstalledComponent
{
    std::string id{};                         /**< The component. */
    std::string name{};                       /**< Its name for people. */
    ComponentKind kind = ComponentKind::Tool; /**< What it is. */
    InstallScope scope = InstallScope::User;  /**< For whom it is installed. */
    std::string origin = "launcher";          /**< "launcher", or how an adopted copy came: "installer", "package", "appimage", "portable", "bundle". */
    std::string channel{};                    /**< The channel it came from (launcher only). */
    std::string current{};                    /**< The current version; for an adopted copy what it says, or "unknown". */
    std::string previous{};                   /**< The version before, kept for rollback; empty if none. */
    std::string staged{};                     /**< A version unpacked and checked, switched at the next start (self-update). */
    std::vector<InstalledVersion> versions{}; /**< The versions in its folder (launcher only). */
    std::vector<std::string> executables{};   /**< Its programs without extension. */
    std::vector<std::string> exports{};       /**< Its folders linked into dependents. */
    std::filesystem::path location{};         /**< The current version folder, or where the adopted copy is. */

    /** @return Whether the launcher installed it and may change it. @since 3.0.0 */
    [[nodiscard]] bool managed() const noexcept;

    /** @param[in] version A version. @return Its entry, or nullptr. @since 3.0.0 */
    [[nodiscard]] const InstalledVersion* find_version(std::string_view version) const;

    /** @return The record as JSON (component.json, "mne-cpp.launcher-component/1"). @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;

    /** @param[in] json A record. @return The component, or nothing if @p json is no record. @since 3.0.0 */
    [[nodiscard]] static std::optional<InstalledComponent> from_json(const JSONObject& json);
};

//=============================================================================================================
/**
 * @brief The installs, updates and removals of MNE-CPP's components on this computer.
 *
 * Not thread-safe: one operation at a time per object; between processes a lock file in the person's state folder
 * refuses a second launcher that changes components at the same time ("busy").
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT Launcher
{
public:
    /** The id of the component that holds MNE Launcher itself. */
    static constexpr std::string_view kSelfId = "launcher";

    /** Reads a small text file (the manifest and its signature). */
    using TextFetcher = std::function<Expected<std::string>(const std::string& url, std::chrono::milliseconds timeout, const std::function<bool()>& cancelled)>;

    /** Downloads @p url into @p part, appending to what it holds (a resume); reports the bytes in the file. */
    using FileFetcher = std::function<Expected<void>(const std::string& url, const std::filesystem::path& part, const std::function<void(std::uint64_t done)>& progress,
                                                     const std::function<bool()>& cancelled)>;

    /** Why nothing may change now, e.g. "MNE Scan (pid 412) has the device meg open"; empty: nothing stops it. */
    using Lockout = std::function<std::string()>;

    /** Uses the platform's helper to run a system-wide operation with administrator rights. */
    using Elevation = std::function<LauncherExpected<JSONObject>(std::string_view operation, const std::vector<std::string>& ids)>;

    /**
     * @brief Where the launcher works and what it trusts.
     *
     * @since 3.0.0
     */
    struct Options
    {
        InstallLayout user_layout = InstallLayout::for_scope(InstallScope::User);       /**< The person's folders. */
        InstallLayout system_layout = InstallLayout::for_scope(InstallScope::AllUsers); /**< Everyone's folders. */
        std::string manifest_url{};                                                     /**< The manifest; empty: the policy's launcher.manifest_url, else the channel's. */
        std::optional<LauncherChannel> channel{};                                       /**< The channel of this object; nothing: the person's settings (a policy's pin wins). */
        std::filesystem::path settings_file{};                                          /**< The person's settings; empty: user_settings_file(). */
        std::vector<std::filesystem::path> policy_files{};                              /**< The administrator's policy files; empty: policy_files(). */
        bool use_policy_files = true;                                                   /**< Whether the administrator's policy files are read at all. */
        std::vector<TrustedKey> trusted_keys{};                                         /**< Keys trusted besides the pinned ones and the policy's. */
        std::string platform{};                                                         /**< The platform; empty: launcher_platform(). */
        std::string architecture{};                                                     /**< The architecture; empty: launcher_architecture(). */
        std::string launcher_version{};                                                 /**< This launcher's version; empty: the build's. */
        std::optional<std::vector<std::filesystem::path>> discovery_roots{};            /**< Where discovery looks; nothing: the platform's places. */
        std::filesystem::path self_executable{};                                        /**< This launcher's executable; empty: none (no self-update staging). */
    };

    //=========================================================================================================
    /**
     * @param[in] options   The folders, the manifest and the trust.
     *
     * @since 3.0.0
     */
    explicit Launcher(Options options);

    /** @param[in] fetcher Reads the manifest and its signature; the default runs curl for http(s). @since 3.0.0 */
    void set_text_fetcher(TextFetcher fetcher);

    /** @param[in] fetcher Downloads archives; the default runs curl for http(s), with resume. @since 3.0.0 */
    void set_file_fetcher(FileFetcher fetcher);

    /**
     * Resolve the current official Meta FAIR Universal Brain Model checkpoint without fetching weights.
     * @param[in] size   xtiny, tiny, small or base.
     * @param[in] task   Cancellation.
     * @return Revision, source, file digests, size, model id and licence for the person to review.
     * @since 3.0.0
     */
    [[nodiscard]] LauncherExpected<JSONObject> latest_ubm(std::string_view size, const LauncherTask& task = {}) const;

    /** @return Local UBM revisions and folders, checking both files against the installation record offline. @since 3.0.0 */
    [[nodiscard]] JSONArray local_ubm() const;

    /**
     * Install a reviewed checkpoint in a per-revision ModelStore folder, not in the executable catalog.
     * @param[in] release   The result of latest_ubm().
     * @param[in] consent   The person's decision for this exact model id and licence.
     * @param[in] task      Progress, cancellation and acquisition lockout.
     * @return The release with its verified local folder, or the reason the download failed.
     * @since 3.0.0
     */
    [[nodiscard]] LauncherExpected<JSONObject> install_ubm(const JSONObject& release, const HumanConsent& consent, const LauncherTask& task = {});

    /**
     * @param[in] lockout   Says why nothing may change now; the default reads the instance files of the running
     *                      applications (an MNE Scan with an open device).
     *
     * @since 3.0.0
     */
    void set_lockout(Lockout lockout);

    /** @param[in] elevation Runs operations for everyone with administrator rights; empty: they fail with elevation_required. @since 3.0.0 */
    void set_elevation(Elevation elevation);

    //=========================================================================================================
    /** @return The channel followed: the policy's, else Options::channel, else the person's settings, else stable. @since 3.0.0 */
    [[nodiscard]] LauncherChannel channel() const;

    /** @return Whether the administrator's policy decides the channel. @since 3.0.0 */
    [[nodiscard]] bool channel_managed() const;

    /**
     * @param[in] chosen    The channel to follow.
     *
     * @return Nothing, or "managed" (the policy decides it) or "failed".
     *
     * @since 3.0.0
     */
    LauncherExpected<void> set_channel(LauncherChannel chosen);

    /** @return The scope new components get: the person's settings, else "user". @since 3.0.0 */
    [[nodiscard]] InstallScope default_scope() const;

    /** @param[in] chosen The scope. @return Nothing, or "failed". @since 3.0.0 */
    LauncherExpected<void> set_default_scope(InstallScope chosen);

    /** @return The URL of the channel's manifest. @since 3.0.0 */
    [[nodiscard]] std::string manifest_url() const;

    /** @return The trusted keys: pinned, the policy's and the options'. @since 3.0.0 */
    [[nodiscard]] std::vector<TrustedKey> trusted_keys() const;

    /** @param[in] scope A scope. @return Its folders. @since 3.0.0 */
    [[nodiscard]] const InstallLayout& layout(InstallScope scope) const noexcept;

    //=========================================================================================================
    /**
     * Fetches, verifies and parses the channel's manifest; once per object unless @p refresh. Offline, the last
     * verified manifest of the channel is used (verified again).
     *
     * @param[in] refresh   Fetch again.
     * @param[in] task      Cancellation.
     *
     * @return The manifest, or manifest_unavailable, signature_invalid, manifest_invalid or stale_manifest.
     *
     * @since 3.0.0
     */
    LauncherExpected<const ComponentManifest*> manifest(bool refresh = false, const LauncherTask& task = {});

    //=========================================================================================================
    /**
     * @return The components installed by the launcher (both scopes) and those adopted; one per id, the launcher's
     *         copy first. Offline; discover() refreshes the adopted ones.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<InstalledComponent> installed() const;

    /** @param[in] id A component. @return It, if installed (see installed()). @since 3.0.0 */
    [[nodiscard]] std::optional<InstalledComponent> find_installed(std::string_view id) const;

    //=========================================================================================================
    /**
     * Finds what native packages and copies unpacked by hand hold, for the components of the manifest (the last
     * verified one), and records them as adopted; adoptions whose copy is gone are forgotten.
     *
     * @return The adopted components.
     *
     * @since 3.0.0
     */
    std::vector<InstalledComponent> discover();

    //=========================================================================================================
    /**
     * @param[in] online    Whether to fetch the manifest (else the last verified one, if any).
     * @param[in] task      Cancellation.
     *
     * @return {"channel", "channel_managed", "default_scope", "layouts", "online" (@p online), "manifest" (serial,
     *         published, url), "manifest_error" (online, when the channel's manifest was not read: also when the last
     *         verified one is used; details.reason "not_published" or "unreachable"), "locked_out", "components": [{"id", "name", "kind", "description", "available",
     *         "installed" (the record or null), "update_available", "update_downloaded" (its archive is downloaded and
     *         checked, prefetch()), "download_size", "release_notes_url", "manual_url", "source_url" (find_component_links()), "running"}]}.
     *
     * @since 3.0.0
     */
    [[nodiscard]] JSONObject status(bool online, const LauncherTask& task = {});

    //=========================================================================================================
    /**
     * Installs components of the manifest with their dependencies; one already at the manifest's version is left.
     *
     * @param[in] ids     The components.
     * @param[in] scope   For whom; nothing: default_scope() (an installed component keeps its scope).
     * @param[in] task    Progress, cancellation and how long to wait for running programs.
     *
     * @return {"installed": [{"id", "version", "previous", "scope", "staged"}], "unchanged": [ids]}, or the error.
     *
     * @since 3.0.0
     */
    LauncherExpected<JSONObject> install(const std::vector<std::string>& ids, std::optional<InstallScope> scope, const LauncherTask& task = {});

    //=========================================================================================================
    /**
     * Updates installed components to the manifest's versions; an adopted copy gets a copy managed by the launcher
     * beside it. The launcher itself goes first when the manifest needs a newer one.
     *
     * @param[in] ids     The components; empty: every installed one with a newer version.
     * @param[in] task    Progress, cancellation and waiting.
     *
     * @return {"installed": [...], "unchanged": [ids], "superseded": [{"id", "origin", "location"}]}, or the error.
     *
     * @since 3.0.0
     */
    LauncherExpected<JSONObject> update(const std::vector<std::string>& ids, const LauncherTask& task = {});

    //=========================================================================================================
    /**
     * Removes components the launcher installed, with all their versions; refused for one another installed
     * component needs ("required_by") and for an adopted copy ("not_managed").
     *
     * @param[in] ids     The components.
     * @param[in] task    Cancellation and waiting.
     *
     * @return {"removed": [ids], "freed_bytes"}, or the error.
     *
     * @since 3.0.0
     */
    LauncherExpected<JSONObject> remove(const std::vector<std::string>& ids, const LauncherTask& task = {});

    //=========================================================================================================
    /**
     * Checks every file of the current versions against the hashes taken at installation and installs a damaged
     * version again from the archive it came from.
     *
     * @param[in] ids     The components; empty: every one the launcher installed.
     * @param[in] task    Progress, cancellation and waiting.
     *
     * @return {"repaired": [{"id", "version", "damaged": [files]}], "intact": [ids]}, or the error.
     *
     * @since 3.0.0
     */
    LauncherExpected<JSONObject> repair(const std::vector<std::string>& ids, const LauncherTask& task = {});

    //=========================================================================================================
    /**
     * Switches components back to their previous version (the current one becomes the previous).
     *
     * @param[in] ids     The components.
     * @param[in] task    Cancellation and waiting.
     *
     * @return {"rolled_back": [{"id", "version", "previous"}]}, or the error.
     *
     * @since 3.0.0
     */
    LauncherExpected<JSONObject> rollback(const std::vector<std::string>& ids, const LauncherTask& task = {});

    //=========================================================================================================
    /**
     * Switches a staged version of the launcher itself (see install()) to current; called when the launcher starts.
     *
     * @return The version switched to, nothing if none was staged, or application_running (another launcher runs
     *         from the current version).
     *
     * @since 3.0.0
     */
    LauncherExpected<std::optional<std::string>> apply_staged_update();

    //=========================================================================================================
    /**
     * Downloads update archives for installed components and their dependencies and checks each archive's size,
     * SHA-256 and signature without installing it. A later update only needs to unpack the archives and switch
     * versions. Background downloads leave the installation unchanged while a component runs or MNE Scan acquires.
     *
     * @param[in] ids     The installed components; empty: every one with an update.
     * @param[in] task    Progress and cancellation.
     *
     * @return {"downloaded": [{"id", "version", "bytes"}], "ready": [ids downloaded before]}, or the error.
     *
     * @since 3.0.0
     */
    LauncherExpected<JSONObject> prefetch(const std::vector<std::string>& ids = {}, const LauncherTask& task = {});

    //=========================================================================================================
    /**
     * Starts the program of an installed component (an application, MNE Launcher's window) and does not wait for it.
     *
     * @param[in] id          The component.
     * @param[in] arguments   Arguments of the program.
     *
     * @return {"id", "program", "pid"}, or not_installed, no_program or failed.
     *
     * @since 3.0.0
     */
    LauncherExpected<JSONObject> open(std::string_view id, const std::vector<std::string>& arguments = {});

    //=========================================================================================================
    /**
     * @param[in] component   An installed component.
     *
     * @return The program open() starts: the executable named like the component, else a window ("_gui"), else
     *         the first, in its version folder (bin/\<name\>, the app bundle bin/\<name\>.app on macOS) or the
     *         adopted copy (an app bundle, an AppImage); empty if it has none.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::filesystem::path program_path(const InstalledComponent& component) const;

    //=========================================================================================================
    /**
     * @param[in] component   An installed component.
     *
     * @return Its programs that run now, e.g. "mne_scan (pid 4711)": instance files of its executables and processes
     *         whose executable lies in its folder; this process is left out.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<std::string> running_programs(const InstalledComponent& component) const;

    /** @return Why nothing may change now (the lockout); empty if it may. @since 3.0.0 */
    [[nodiscard]] std::string locked_out() const;

private:
    LauncherExpected<JSONObject> install_with(const std::vector<std::string>& ids, std::optional<InstallScope> scope, bool updating, const LauncherTask& task);
    LauncherExpected<void> install_component(const LauncherComponent& component, std::optional<InstallScope> scope, bool updating, const LauncherTask& task,
                                             JSONObject& results, int depth);
    /** Takes back what a cancelled install or update installed (results["installed"]): the records of @p before, or nothing. */
    void take_back(const JSONObject& results, const std::map<std::string, InstalledComponent>& before) const;
    LauncherExpected<std::filesystem::path> download(const std::string& id, const std::string& url, std::uint64_t size, const std::string& sha256,
                                                     const std::string& signature, const LauncherTask& task);
    LauncherExpected<void> unpack_version(const InstallLayout& layout, const std::string& id, const std::string& version, const std::filesystem::path& archive,
                                          const std::vector<ComponentDependency>& dependencies, const LauncherTask& task);
    LauncherExpected<void> wait_until_free(const std::vector<InstalledComponent>& components, const LauncherTask& task) const;
    std::optional<LauncherExpected<JSONObject>> elevate_if_needed(const std::vector<InstallScope>& scopes, std::string_view operation,
                                                                  const std::vector<std::string>& ids);
    [[nodiscard]] std::optional<ComponentManifest> cached_manifest() const;
    [[nodiscard]] InstallScope target_scope(std::string_view id, std::optional<InstallScope> scope) const;
    [[nodiscard]] bool runs_this_launcher(const InstalledComponent& component) const;

    Options m_options;
    TextFetcher m_textFetcher;
    FileFetcher m_fileFetcher;
    Lockout m_lockout;
    Elevation m_elevation;
    std::optional<ComponentManifest> m_manifest;
    std::optional<LauncherError> m_fetchError; /**< Why the channel's manifest was not read at the last try; the last verified one was used. */
};

//=============================================================================================================
/**
 * The acquisition lockout across processes: an MNE Scan (or any application on the shared frame) whose instance
 * file lists an open device.
 *
 * @return Why nothing may change now, e.g. "mne_scan (pid 412) has the device meg open"; empty if nothing is open.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::string acquisition_lockout();

} // namespace mne

#endif // ENGINE_LAUNCHER_H
