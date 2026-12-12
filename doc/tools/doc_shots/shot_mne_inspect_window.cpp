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

#include <inspect_profile.h>

#include <mne/engine/engine.h>

#include <memory>

namespace DOCSHOTS
{

bool renderMneInspectWindow(const ShotSpec& spec, const QString& outPath, bool& skipped, QString& err)
{
    AnalyzeWindowShotProfile inspect;
    inspect.description = mne::inspect_application_description();
    inspect.window = mne::inspect_window_profile();
    inspect.setup = [](mne::viz::Application& application, mne::AnalyzeSession& session) -> std::shared_ptr<void> {
        application.registry().set_admission(mne::inspect_admission);
        return std::make_shared<mne::InspectCommands>(application, session);
    };
    return renderAnalyzeProfileWindow(spec, outPath, skipped, err, inspect);
}

} // namespace DOCSHOTS
