//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     launcher_environment.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    LauncherEnvironment: the person's folders or those of a root.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "launcher_environment.h"

#include <mne/base/base.h>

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

std::filesystem::path program_of(const char* name)
{
#if defined(_WIN32)
    return launcher_programs_dir(executable_dir()) / (std::string(name) + ".exe");
#else
    return launcher_programs_dir(executable_dir()) / name;
#endif
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::filesystem::path mne::launcher_programs_dir(const std::filesystem::path& executable_dir)
{
    const std::filesystem::path contents = executable_dir.parent_path();
    if (executable_dir.filename() == "MacOS" && contents.filename() == "Contents" && contents.parent_path().extension() == ".app") {
        return contents.parent_path().parent_path();
    }
    return executable_dir;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

LauncherEnvironment LauncherEnvironment::detect(const std::filesystem::path& root, const std::string& manifest)
{
    LauncherEnvironment environment;
    std::filesystem::path chosen = root;
    if (chosen.empty()) {
        if (const char* variable = std::getenv("MNE_LAUNCHER_ROOT"); variable != nullptr && *variable != '\0') { // NOLINT(concurrency-mt-unsafe): read-only
            chosen = path_from_utf8(variable);
        }
    }
    environment.launcher.manifest_url = manifest;
    environment.clients = McpClientHome::detect();
    environment.program = program_of("mne_launcher_gui");
    environment.gateway = program_of("mne_mcp");
    environment.launcher.self_executable = environment.program;
    if (!chosen.empty()) {
        // Everything stays in the root: components, records, the registration at login and the clients' files
        std::error_code ec;
        chosen = std::filesystem::absolute(chosen, ec);
        environment.launcher.user_layout = InstallLayout::at_root(chosen, InstallScope::User);
        environment.launcher.system_layout = InstallLayout::at_root(chosen, InstallScope::AllUsers);
        environment.launcher.discovery_roots = std::vector<std::filesystem::path>{};
        environment.autostart.root = chosen / "home";
        environment.clients.home = chosen / "home";
        environment.clients.app_data = chosen / "home" / "AppData" / "Roaming";
        environment.clients.config_home = chosen / "home" / ".config";
    }
    return environment;
}

//=============================================================================================================

std::filesystem::path LauncherEnvironment::settings() const
{
    return launcher.settings_file.empty() ? user_settings_file() : launcher.settings_file;
}

//=============================================================================================================

std::vector<std::filesystem::path> LauncherEnvironment::policies() const
{
    if (!launcher.use_policy_files) {
        return {};
    }
    return launcher.policy_files.empty() ? policy_files() : launcher.policy_files;
}

//=============================================================================================================

LauncherBackgroundControl LauncherEnvironment::background() const
{
    LauncherBackgroundControl control;
    control.state_file = LauncherBackgroundState::file_of(launcher.user_layout);
    control.settings_file = settings();
    control.policy_files = policies();
    control.autostart = autostart;
    control.program = program;
    control.start = start;
    control.arguments = {"--background"};
    if (!autostart.root.empty()) {
        // A root: the process it starts works on the same root
        control.arguments.insert(control.arguments.end(), {"--root", utf8_from_path(launcher.user_layout.components)});
    }
    return control;
}
