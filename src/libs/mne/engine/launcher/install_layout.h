//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     install_layout.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    InstallLayout: where MNE Launcher puts the components of a scope (one person, or everyone on the
 *           computer) and its own records.
 *
 * T28.1, D63. Every component has a folder of its own with a folder per installed version:
 *
 *     \<components\>/\<id\>/\<version\>/...     what the archive holds, and the exports of its dependencies
 *     \<components\>/\<id\>/component.json    the record: the current and the previous version (the atomic switch)
 *     \<components\>/\<id\>/current           a link to the current version folder (macOS, Linux)
 *     \<state\>/downloads/\<sha256\>.part     downloads, resumed after an interruption
 *     \<state\>/manifests/\<channel\>.json    the last verified manifest of each channel, with its signature
 *     \<state\>/adopted/\<id\>.json           what discovery found installed by a native package or by hand
 *
 * | Scope | Platform | components | state |
 * |---|---|---|---|
 * | user | macOS | ~/Applications/MNE-CPP | ~/Library/Application Support/MNE-CPP/launcher |
 * | user | Windows | %LOCALAPPDATA%\\Programs\\MNE-CPP | %LOCALAPPDATA%\\MNE-CPP\\launcher |
 * | user | Linux | $XDG_DATA_HOME/mne-cpp (~/.local/share/mne-cpp) | $XDG_STATE_HOME/mne-cpp/launcher (~/.local/state) |
 * | all | macOS | /Applications/MNE-CPP | /Library/Application Support/MNE-CPP/launcher |
 * | all | Windows | %ProgramFiles%\\MNE-CPP | %ProgramData%\\MNE-CPP\\launcher |
 * | all | Linux | /opt/mne-cpp | /var/lib/mne-cpp/launcher |
 *
 * A root given explicitly (mne_launcher --root, tests, a shared folder of a cluster) holds both: the components in it
 * and the state in \<root\>/launcher-state.
 */

#ifndef ENGINE_INSTALL_LAYOUT_H
#define ENGINE_INSTALL_LAYOUT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/json.h>
#include <mne/engine/engine_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * For whom components are installed.
 *
 * @since 3.0.0
 */
enum class InstallScope
{
    User,    /**< The person who installs, without administrator rights; the default (D36). */
    AllUsers /**< Everyone on the computer; needs administrator rights. */
};

/** @param[in] scope A scope. @return Its name: "user" or "all". @since 3.0.0 */
ENGINESHARED_EXPORT std::string_view install_scope_name(InstallScope scope) noexcept;

/** @param[in] name A name. @return The scope of that name, or nothing. @since 3.0.0 */
ENGINESHARED_EXPORT std::optional<InstallScope> parse_install_scope(std::string_view name) noexcept;

/** @return The platform of this build as manifests name it: "macos", "windows", "linux" or "wasm". @since 3.0.0 */
ENGINESHARED_EXPORT std::string_view launcher_platform() noexcept;

/** @return The architecture of this build as manifests name it: "x86_64" or "arm64" (else cpu_architecture()). @since 3.0.0 */
ENGINESHARED_EXPORT std::string launcher_architecture();

//=============================================================================================================
/**
 * @brief The folders of one scope: where the components go and where the launcher keeps its records.
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT InstallLayout
{
    InstallScope scope = InstallScope::User; /**< For whom. */
    std::filesystem::path components{};      /**< The folder of the component folders. */
    std::filesystem::path state{};           /**< The launcher's records, downloads and verified manifests. */

    //=========================================================================================================
    /**
     * @param[in] scope   A scope.
     *
     * @return The platform's folders of @p scope (see the table of this file).
     *
     * @since 3.0.0
     */
    [[nodiscard]] static InstallLayout for_scope(InstallScope scope);

    //=========================================================================================================
    /**
     * @param[in] root    A folder.
     * @param[in] scope   The scope it stands for.
     *
     * @return The components in @p root and the state in root/launcher-state.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static InstallLayout at_root(const std::filesystem::path& root, InstallScope scope = InstallScope::User);

    /** @param[in] id A component. @return Its folder. @since 3.0.0 */
    [[nodiscard]] std::filesystem::path component_dir(std::string_view id) const;

    /** @param[in] id A component. @param[in] version A version. @return The folder of that version. @since 3.0.0 */
    [[nodiscard]] std::filesystem::path version_dir(std::string_view id, std::string_view version) const;

    /** @param[in] id A component. @return Its record, component.json. @since 3.0.0 */
    [[nodiscard]] std::filesystem::path record_file(std::string_view id) const;

    /** @return The folder of the downloads. @since 3.0.0 */
    [[nodiscard]] std::filesystem::path downloads_dir() const;

    /** @return {"scope", "components", "state"}. @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;
};

} // namespace mne

#endif // ENGINE_INSTALL_LAYOUT_H
