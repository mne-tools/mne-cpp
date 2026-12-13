//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     shot_mne_inspect_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 *
 * @brief    Renderer for the `mne_inspect_window` shot kind.
 */

#include "shot_mne_inspect_window.h"

#include "shot_mne_analyze_window.h"

#include <inspect_library_commands.h>
#include <inspect_library_view.h>
#include <inspect_profile.h>

#include <mne/engine/engine.h>

#include <functional>
#include <memory>
#include <utility>

namespace DOCSHOTS
{

bool renderMneInspectWindow(const ShotSpec& spec, const QString& outPath, bool& skipped, QString& err)
{
    AnalyzeWindowShotProfile inspect;
    inspect.description = mne::inspect_application_description();
    inspect.window = mne::inspect_window_profile();
    // The commands of MNE Inspect and its library, and the library's view in the window, as in mne_inspect
    struct Commands
    {
        Commands(mne::viz::Application& application, mne::AnalyzeSession& session)
        : inspect(application, session)
        , library([&application](std::function<void()> task) { application.post(std::move(task)); })
        , libraryCommands(application, library)
        {
        }
        mne::InspectCommands inspect;
        mne::InspectLibrarySession library;
        mne::InspectLibraryCommands libraryCommands;
    };
    inspect.setup = [](mne::viz::Application& application, mne::AnalyzeSession& session) -> std::shared_ptr<void> {
        application.registry().set_admission(mne::inspect_admission);
        return std::make_shared<Commands>(application, session);
    };
    inspect.extend = [](mne::viz::ApplicationFrame& frame, mne::viz::Application& application, const std::shared_ptr<void>& setup,
                        mne::AnalyzeWindowProfile& window) -> std::shared_ptr<void> {
        auto view = std::make_shared<mne::InspectLibraryView>(frame, application, std::static_pointer_cast<Commands>(setup)->library);
        window.extension = view.get();
        return view;
    };
    return renderAnalyzeProfileWindow(spec, outPath, skipped, err, inspect);
}

} // namespace DOCSHOTS
