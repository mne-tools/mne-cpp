//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     launcher_environment.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    LauncherEnvironment: the folders, files and programs MNE Launcher's window and background process work
 *           with - the person's own, or those of a root (portable installs, tests, doc shots, workflow scenarios).
 */

#ifndef MNE_LAUNCHER_ENVIRONMENT_H
#define MNE_LAUNCHER_ENVIRONMENT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/engine/engine.h>
#include <mne/engine/mcp_clients.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Where MNE Launcher's window and background process find and keep things.
 *
 * @since 3.0.0
 */
struct LauncherEnvironment
{
    Launcher::Options launcher{};                                                                                 /**< The launcher's folders, manifest, settings and policy. */
    McpClientHome clients{};                                                                                      /**< Where the MCP clients keep their configuration files. */
    AutostartOptions autostart{};                                                                                 /**< Where the background process is registered at login. */
    std::filesystem::path program{};                                                                              /**< mne_launcher_gui, the window and the background process. */
    std::filesystem::path gateway{};                                                                              /**< mne_mcp, the MCP gateway the clients start. */
    std::function<void(const std::string& url)> open_url{};                                                       /**< Opens release notes; empty: the default browser. */
    std::function<Expected<std::int64_t>(const std::filesystem::path&, const std::vector<std::string>&)> start{}; /**< Starts a program of the launcher detached (the window, the background process); empty: start_detached_process(). @since 3.0.0 */

    //=========================================================================================================
    /**
     * The person's own folders, or those of @p root: the components and records in it (discovery only there), as
     * mne_launcher --root. Without @p root the environment variable MNE_LAUNCHER_ROOT is used, so a program started
     * by the gateway (a workflow scenario) finds the root too.
     *
     * @param[in] root       A root; empty: MNE_LAUNCHER_ROOT, else the person's folders.
     * @param[in] manifest   The manifest (a URL or file, "{channel}" for the channel); empty: the channel's.
     *
     * @return The environment, with the programs next to this one.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static LauncherEnvironment detect(const std::filesystem::path& root = {}, const std::string& manifest = {});

    /** @return The person's settings.json. @since 3.0.0 */
    [[nodiscard]] std::filesystem::path settings() const;

    /** @return The administrator's policy files that apply. @since 3.0.0 */
    [[nodiscard]] std::vector<std::filesystem::path> policies() const;

    /** @return The background process's files, program and registration. @since 3.0.0 */
    [[nodiscard]] LauncherBackgroundControl background() const;
};

//=============================================================================================================
/**
 * @param[in] executable_dir   The folder of this program (executable_dir()).
 *
 * @return The folder of MNE-CPP's programs: @p executable_dir, or for a program in an app bundle of macOS
 *         (bin/mne_launcher_gui.app/Contents/MacOS) the folder of the bundle (bin), where mne_mcp and the others are.
 *
 * @since 3.0.0
 */
std::filesystem::path launcher_programs_dir(const std::filesystem::path& executable_dir);

} // namespace mne

#endif // MNE_LAUNCHER_ENVIRONMENT_H
