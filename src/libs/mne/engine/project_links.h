//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     project_links.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The links of MNE-CPP (website, documentation, GitHub, release notes, issues, forum, citation, licences)
 *           and of each component, and the diagnostic facts of a build, in one place for every application.
 *
 * Every application on the shared frame shows the same links (Help menu, About, the version popover of the top bar)
 * and MNE Launcher shows them in its menu-bar or tray menu and for each component (Manual, Release notes, Source).
 * They are kept here only, so that they agree; the commands that open them (app.link.*) open the web browser only for
 * a person (may_open_externally()).
 */

#ifndef ENGINE_PROJECT_LINKS_H
#define ENGINE_PROJECT_LINKS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "engine_global.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <span>
#include <string>
#include <string_view>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief A page about MNE-CPP on the web.
 *
 * @since 3.0.0
 */
struct ProjectLink
{
    std::string_view id;          /**< E.g. "website"; the command app.link.\<id\> opens it. */
    std::string_view label;       /**< E.g. "Website", shown as "Website ↗". */
    std::string_view url;         /**< The address. */
    std::string_view description; /**< What a person finds there. */
};

/** @return The links of MNE-CPP, in the order the applications show them. @since 3.0.0 */
ENGINESHARED_EXPORT std::span<const ProjectLink> project_links() noexcept;

/** @param[in] id A link's id, e.g. "forum". @return The link, or nullptr. @since 3.0.0 */
ENGINESHARED_EXPORT const ProjectLink* find_project_link(std::string_view id) noexcept;

//=============================================================================================================
/**
 * @brief The pages of one component of MNE-CPP: its manual and its source code.
 *
 * @since 3.0.0
 */
struct ComponentLinks
{
    std::string_view id;     /**< The component, as in MNE Launcher's catalog, e.g. "mne_browse". */
    std::string_view manual; /**< Its manual; empty: none. */
    std::string_view source; /**< Its source code on GitHub; empty: none. */
};

/** @param[in] id A component of the catalog, e.g. "mne_browse". @return Its pages, or nullptr. @since 3.0.0 */
ENGINESHARED_EXPORT const ComponentLinks* find_component_links(std::string_view id) noexcept;

//=============================================================================================================
/**
 * @brief What a person tells about the build when asking for help: copied by "Copy diagnostic info", prefilled into a
 * new GitHub issue.
 *
 * @since 3.0.0
 */
struct DiagnosticFacts
{
    std::string application{};  /**< E.g. "MNE Browse". */
    std::string version{};      /**< E.g. "3.0.0". */
    std::string commit{};       /**< The Git commit of the build. */
    std::string built{};        /**< When it was built. */
    std::string platform{};     /**< The operating system and architecture (build_platform()). */
    std::string backend{};      /**< The window backend, e.g. "sdl"; empty without a window. */
    std::string channel{};      /**< MNE Launcher's channel followed, e.g. "stable". */
    std::string installation{}; /**< How it was installed and for whom, e.g. "MNE Launcher, for you". */
    std::string location{};     /**< Where it is installed. */
};

/** @return The operating system, its version and the architecture of this build, e.g. "macOS 15.2 (arm64)". @since 3.0.0 */
ENGINESHARED_EXPORT std::string build_platform();

/** @param[in] facts The facts. @return Them as lines "Name: value", for the clipboard and an issue. @since 3.0.0 */
ENGINESHARED_EXPORT std::string diagnostic_text(const DiagnosticFacts& facts);

/**
 * @param[in] facts The facts.
 *
 * @return The address of a new issue of MNE-CPP on GitHub, its text prefilled with headings for the problem and the
 *         steps, and the facts.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::string new_issue_url(const DiagnosticFacts& facts);

} // namespace mne

#endif // ENGINE_PROJECT_LINKS_H
