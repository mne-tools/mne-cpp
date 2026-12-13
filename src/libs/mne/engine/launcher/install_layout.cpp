//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     install_layout.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    InstallLayout definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "install_layout.h"
#include <mne/base/process.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdlib>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** @return The variable @p name as a path, or @p fallback if it is not set. */
std::filesystem::path variable_path(const char* name, const std::filesystem::path& fallback)
{
    const char* value = std::getenv(name); // NOLINT(concurrency-mt-unsafe): read-only
    return value != nullptr && *value != '\0' ? path_from_utf8(value) : fallback;
}

[[maybe_unused]] std::filesystem::path home()
{
    return variable_path("HOME", std::filesystem::path("/"));
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string_view mne::install_scope_name(InstallScope scope) noexcept
{
    return scope == InstallScope::AllUsers ? "all" : "user";
}

//=============================================================================================================

std::optional<InstallScope> mne::parse_install_scope(std::string_view name) noexcept
{
    if (name == "user") {
        return InstallScope::User;
    }
    if (name == "all") {
        return InstallScope::AllUsers;
    }
    return std::nullopt;
}

//=============================================================================================================

std::string_view mne::launcher_platform() noexcept
{
#if defined(__EMSCRIPTEN__)
    return "wasm";
#elif defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#else
    return "linux";
#endif
}

//=============================================================================================================

std::string mne::launcher_architecture()
{
    const std::string_view arch = cpu_architecture();
    if (arch == "arm64" || arch == "aarch64") {
        return "arm64";
    }
    if (arch == "x86_64" || arch == "amd64") {
        return "x86_64";
    }
    return std::string(arch);
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

InstallLayout InstallLayout::for_scope(InstallScope scope)
{
    InstallLayout layout;
    layout.scope = scope;
#if defined(_WIN32)
    if (scope == InstallScope::AllUsers) {
        layout.components = variable_path("ProgramFiles", "C:/Program Files") / "MNE-CPP";
        layout.state = variable_path("ProgramData", "C:/ProgramData") / "MNE-CPP" / "launcher";
    } else {
        const std::filesystem::path local = variable_path("LOCALAPPDATA", variable_path("USERPROFILE", "C:/") / "AppData" / "Local");
        layout.components = local / "Programs" / "MNE-CPP";
        layout.state = local / "MNE-CPP" / "launcher";
    }
#elif defined(__APPLE__)
    if (scope == InstallScope::AllUsers) {
        layout.components = "/Applications/MNE-CPP";
        layout.state = "/Library/Application Support/MNE-CPP/launcher";
    } else {
        layout.components = home() / "Applications" / "MNE-CPP";
        layout.state = home() / "Library" / "Application Support" / "MNE-CPP" / "launcher";
    }
#else
    if (scope == InstallScope::AllUsers) {
        layout.components = "/opt/mne-cpp";
        layout.state = "/var/lib/mne-cpp/launcher";
    } else {
        layout.components = variable_path("XDG_DATA_HOME", home() / ".local" / "share") / "mne-cpp";
        layout.state = variable_path("XDG_STATE_HOME", home() / ".local" / "state") / "mne-cpp" / "launcher";
    }
#endif
    return layout;
}

//=============================================================================================================

InstallLayout InstallLayout::at_root(const std::filesystem::path& root, InstallScope scope)
{
    return InstallLayout{.scope = scope, .components = root, .state = root / "launcher-state"};
}

//=============================================================================================================

std::filesystem::path InstallLayout::component_dir(std::string_view id) const
{
    return components / path_from_utf8(id);
}

//=============================================================================================================

std::filesystem::path InstallLayout::version_dir(std::string_view id, std::string_view version) const
{
    return component_dir(id) / path_from_utf8(version);
}

//=============================================================================================================

std::filesystem::path InstallLayout::record_file(std::string_view id) const
{
    return component_dir(id) / "component.json";
}

//=============================================================================================================

std::filesystem::path InstallLayout::downloads_dir() const
{
    return state / "downloads";
}

//=============================================================================================================

JSONObject InstallLayout::to_json() const
{
    return JSONObject{{"scope", std::string(install_scope_name(scope))}, {"components", utf8_from_path(components)}, {"state", utf8_from_path(state)}};
}
