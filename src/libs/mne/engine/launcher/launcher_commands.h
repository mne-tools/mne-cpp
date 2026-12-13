//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     launcher_commands.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The launcher.* commands of MNE Launcher in a CommandRegistry, for its window, mne_launcher and agents.
 *
 * T28.1, D63. "launcher.list" and "launcher.status" report what is installed and available; "launcher.install",
 * "launcher.update", "launcher.update_all", "launcher.remove", "launcher.repair" and "launcher.rollback" change
 * components and are jobs: launcher_commands() gives each with its work, which a host with jobs (the window,
 * Application::add_job_command(): progress, app.job, app.cancel) runs on a thread of its own; add_launcher_commands()
 * registers them for a host without jobs, where they run on the invoking thread with the progress and cancellation of
 * the LauncherTask it is given. "launcher.open" starts the program of an installed component (T28.3).
 * "launcher.channel" and "launcher.scope" read and set the channel and the scope of new components. Agent consent is
 * no command: only a person switches it (mne_launcher agents, the window).
 */

#ifndef ENGINE_LAUNCHER_COMMANDS_H
#define ENGINE_LAUNCHER_COMMANDS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/engine/command_registry.h>
#include <mne/engine/engine_error.h>
#include <mne/engine/engine_global.h>
#include "launcher.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief A launcher.* command: its registry entry and, for a job, its work.
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT LauncherCommand
{
    /** The work of a job: runs with the validated parameters, reporting through and cancelled by @p task. */
    using Work = std::function<CommandOutcome(const JSONObject& params, const LauncherTask& task)>;

    CommandEntry entry{}; /**< The entry; a short command has its handler, a job has kind Job and no handler. */
    Work work{};          /**< The work of a job; empty for a short command. */
};

//=============================================================================================================
/**
 * @param[in] launcher    The launcher; the commands share it and take turns.
 * @param[in] turns       The mutex of the turns; nullptr: one of their own. A window passes its own to use the
 *                        launcher between the commands too (a refresh on a thread that waits for a running job).
 *
 * @return The launcher.* commands, the jobs with their work.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::vector<LauncherCommand> launcher_commands(std::shared_ptr<Launcher> launcher, std::shared_ptr<std::mutex> turns = nullptr);

//=============================================================================================================
/**
 * Registers the launcher.* commands for a host without jobs: the jobs become commands that run on the invoking
 * thread.
 *
 * @param[in] registry    The registry.
 * @param[in] launcher    The launcher.
 * @param[in] task        Progress and cancellation of the jobs run that way.
 *
 * @return Entries added, or InvalidParameter (no launcher) or the registry's error.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT EngineExpected<std::size_t> add_launcher_commands(CommandRegistry& registry, std::shared_ptr<Launcher> launcher, LauncherTask task = {});

} // namespace mne

#endif // ENGINE_LAUNCHER_COMMANDS_H
