//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     launcher_catalog.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    LauncherCatalog: the components of MNE-CPP as MNE Launcher's window shows them - installed and available,
 *           filtered by a search, in a grid or a list, with the progress of what is being changed.
 */

#ifndef MNE_LAUNCHER_CATALOG_H
#define MNE_LAUNCHER_CATALOG_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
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
 * @brief One component as a card or a row of the window.
 *
 * @since 3.0.0
 */
struct LauncherCard
{
    std::string id{};                   /**< The component, e.g. "mne_scan". */
    std::string name{};                 /**< Its name, e.g. "MNE Scan". */
    std::string description{};          /**< One sentence. */
    std::string kind{};                 /**< "application", "tool", "sdk", "data", "model", "python-env" or "runtime". */
    std::string installed{};            /**< The installed version; empty if not installed. */
    std::string available{};            /**< The channel's version; empty if the channel has none. */
    std::string previous{};             /**< The version kept for rollback; empty if none. */
    std::string origin{};               /**< "launcher", or what installed an adopted copy ("installer", "bundle", ...). */
    std::string scope{};                /**< "user" or "all". */
    std::string release_notes_url{};    /**< Its release notes. */
    std::string manual_url{};           /**< Its manual; empty: none. @since 3.0.0 */
    std::string source_url{};           /**< Its source code; empty: none. @since 3.0.0 */
    std::int64_t size = 0;              /**< The download of the channel's version, bytes. */
    bool update = false;                /**< Whether the channel has a newer version. */
    bool downloaded = false;            /**< Whether that update is downloaded already (the background process). */
    bool for_this_computer = true;      /**< Whether the channel has an archive for this computer. */
    std::vector<std::string> running{}; /**< Its programs that run, e.g. "mne_scan (pid 4711)". */

    std::string job{};      /**< The job changing it now; empty if none. */
    std::string stage{};    /**< "wait", "download", "verify", "unpack", "switch", "remove", or "queued". */
    double fraction = -1.0; /**< How much of the stage is done, 0 to 1; negative if unknown. */
    std::string message{};  /**< What happens, for people. */

    /** @return Whether it is installed here. @since 3.0.0 */
    [[nodiscard]] bool is_installed() const noexcept;

    /** @return Whether it has a program to open (an application). @since 3.0.0 */
    [[nodiscard]] bool opens() const noexcept;

    /** @return Whether a job changes it now. @since 3.0.0 */
    [[nodiscard]] bool busy() const noexcept;

    /** @return The main button: "update", "open", "install", "installed" (nothing to do) or "unavailable". @since 3.0.0 */
    [[nodiscard]] std::string primary() const;

    /** @return The card as JSON (the fields above). @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @brief How the window lays the cards out.
 *
 * @since 3.0.0
 */
enum class CatalogLayout
{
    Grid, /**< Cards in columns. */
    List  /**< A row each, with columns. */
};

/** @param[in] layout A layout. @return "grid" or "list". @since 3.0.0 */
std::string_view catalog_layout_name(CatalogLayout layout) noexcept;

/** @param[in] name A name. @return The layout of that name, or nothing. @since 3.0.0 */
std::optional<CatalogLayout> parse_catalog_layout(std::string_view name) noexcept;

//=============================================================================================================
/**
 * @brief What the window knows of the channel's catalog: only what was checked is claimed (LA-003).
 *
 * @since 3.0.0
 */
enum class CatalogState
{
    Unchecked,  /**< The channel's catalog was not read since the window opened (or the channel changed). */
    Current,    /**< The channel's catalog was read and verified at the last check. */
    Stale,      /**< The last check failed; the catalog verified before is shown. */
    Unavailable /**< The last check failed and no catalog was ever verified: nothing can be installed. */
};

/** @param[in] state A state. @return "unchecked", "current", "stale" or "unavailable". @since 3.0.0 */
std::string_view catalog_state_name(CatalogState state) noexcept;

//=============================================================================================================
/**
 * @brief The components of the channel and the computer, from Launcher::status(), for the window.
 *
 * Installed components come first (the applications, then tools, SDK, data, models, Python and the runtime, each by
 * name), then those that can be installed; a search keeps those whose name, id, kind or description contains every
 * word of it, and the kinds shown (all, applications, tools, data) those of these kinds. MNE Launcher itself (the
 * component "launcher", how it updates itself) is not among them: it is managed from its menu-bar icon and its
 * window's About and settings (self()).
 *
 * @since 3.0.0
 */
class LauncherCatalog
{
public:
    //=========================================================================================================
    /**
     * Takes the components and the channel of Launcher::status(); the progress of busy components is kept. Only a
     * status read online ("online": true) changes what is known of the catalog (state(), manifest_error()); another
     * channel starts unchecked.
     *
     * @param[in] status   The status.
     *
     * @since 3.0.0
     */
    void set_status(const JSONObject& status);

    /** @return Every component. @since 3.0.0 */
    [[nodiscard]] const std::vector<LauncherCard>& cards() const noexcept;

    /** @return The installed components the search keeps, in their order. @since 3.0.0 */
    [[nodiscard]] std::vector<const LauncherCard*> installed() const;

    /** @return The components that can be installed and that the search keeps, in their order. @since 3.0.0 */
    [[nodiscard]] std::vector<const LauncherCard*> available() const;

    /** @param[in] id A component. @return Its card; nullptr if unknown. @since 3.0.0 */
    [[nodiscard]] const LauncherCard* find(std::string_view id) const;

    /** @return The installed components with an update. @since 3.0.0 */
    [[nodiscard]] std::vector<std::string> updates() const;

    /** @return MNE Launcher itself, which cards() leaves out; nullptr if neither the channel nor the computer has it. @since 3.0.0 */
    [[nodiscard]] const LauncherCard* self() const noexcept;

    /** @return The newer version of MNE Launcher in the channel ("Update MNE-CPP to x.y and restart"); empty if none. @since 3.0.0 */
    [[nodiscard]] std::string self_update() const;

    /** @return The channel followed ("stable", "beta", "nightly"). @since 3.0.0 */
    [[nodiscard]] const std::string& channel() const noexcept;

    /** @return Whether the administrator's policy decides the channel. @since 3.0.0 */
    [[nodiscard]] bool channel_managed() const noexcept;

    /** @return For whom new components are installed: "user" or "all". @since 3.0.0 */
    [[nodiscard]] const std::string& default_scope() const noexcept;

    /** @return When the channel's manifest was published; empty without one. @since 3.0.0 */
    [[nodiscard]] const std::string& published() const noexcept;

    /** @return Why the manifest could not be read at the last check; empty if it could or was not checked. @since 3.0.0 */
    [[nodiscard]] const std::string& manifest_error() const noexcept;

    /** @return What a person can do about manifest_error(); empty without one. @since 3.0.0 */
    [[nodiscard]] const std::string& manifest_hint() const noexcept;

    /** @return Whether the last check found the channel not published (HTTP 404, no such file). @since 3.0.0 */
    [[nodiscard]] bool manifest_unpublished() const noexcept;

    /** @return What is known of the channel's catalog. @since 3.0.0 */
    [[nodiscard]] CatalogState state() const noexcept;

    /** @return Why nothing may change now (MNE Scan acquires); empty if it may. @since 3.0.0 */
    [[nodiscard]] const std::string& locked_out() const noexcept;

    /** @return The launcher's version. @since 3.0.0 */
    [[nodiscard]] const std::string& launcher_version() const noexcept;

    /** @return Where the person's components are. @since 3.0.0 */
    [[nodiscard]] const std::string& components_folder() const noexcept;

    //=========================================================================================================
    /**
     * @param[in] query   Words the cards must contain; empty for all.
     *
     * @since 3.0.0
     */
    void set_query(std::string query);

    /** @return The search. @since 3.0.0 */
    [[nodiscard]] const std::string& query() const noexcept;

    /** @param[in] show The kinds shown: "all", "applications", "tools" (tools, SDK, runtime) or "data" (data, models, Python). @since 3.0.0 */
    void set_show(std::string show);

    /** @return The kinds shown. @since 3.0.0 */
    [[nodiscard]] const std::string& show() const noexcept;

    /** @param[in] layout Grid or list. @since 3.0.0 */
    void set_layout(CatalogLayout layout) noexcept;

    /** @return Grid or list. @since 3.0.0 */
    [[nodiscard]] CatalogLayout layout() const noexcept;

    /** @param[in] id The component shown in the inspector; empty for none. @since 3.0.0 */
    void set_selected(std::string id);

    /** @return The component shown in the inspector; empty for none. @since 3.0.0 */
    [[nodiscard]] const std::string& selected() const noexcept;

    //=========================================================================================================
    /**
     * Marks components as changed by a job.
     *
     * @param[in] ids   The components.
     * @param[in] job   The job.
     *
     * @since 3.0.0
     */
    void begin(const std::vector<std::string>& ids, const std::string& job);

    //=========================================================================================================
    /**
     * The progress of a component.
     *
     * @param[in] id         The component.
     * @param[in] stage      The stage.
     * @param[in] fraction   How much of it is done, 0 to 1; negative if unknown.
     * @param[in] message    What happens.
     *
     * @since 3.0.0
     */
    void progress(std::string_view id, std::string stage, double fraction, std::string message);

    /** @param[in] job A job that ended: its components are no longer busy. @since 3.0.0 */
    void end(std::string_view job);

    /** @return Whether a job changes a component now. @since 3.0.0 */
    [[nodiscard]] bool busy() const;

    /** @return {"channel", "catalog" (catalog_state_name()), "layout", "show", "query", "selected", "installed": [ids], "available": [ids], "updates", "busy": [ids], "self": the launcher's card or null}. @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;

private:
    [[nodiscard]] bool matches(const LauncherCard& card) const;
    LauncherCard* find_mutable(std::string_view id);

    std::vector<LauncherCard> m_cards;
    std::optional<LauncherCard> m_self;
    std::string m_channel{"stable"};
    bool m_channelManaged = false;
    std::string m_scope{"user"};
    std::string m_published;
    std::string m_manifestError;
    std::string m_manifestHint;
    bool m_unpublished = false;
    CatalogState m_state = CatalogState::Unchecked;
    std::string m_lockedOut;
    std::string m_version;
    std::string m_folder;
    std::string m_query;
    std::string m_show{"all"};
    CatalogLayout m_layout = CatalogLayout::Grid;
    std::string m_selected;
};

//=============================================================================================================
/**
 * @param[in] bytes   A size.
 *
 * @return It for people: "820 KB", "48.2 MB", "1.6 GB".
 *
 * @since 3.0.0
 */
std::string launcher_size_text(std::int64_t bytes);

} // namespace mne

#endif // MNE_LAUNCHER_CATALOG_H
