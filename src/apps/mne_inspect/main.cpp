//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    mne_inspect 3.0: the quick viewer beside MNE Analyze (D62, T27.1) - MNE Analyze's core and views with the
 *           profile of MNE Inspect on the shared application frame, in the backend chosen with --backend (qt or sdl),
 *           headless with --headless --control, its read-only registry with --registry-json; the files and subject
 *           folders given are opened side by side.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inspect_library_commands.h"
#include "inspect_library_view.h"
#include "inspect_profile.h"

#include <analyze_command_line.h>
#include <analyze_commands.h>
#include <analyze_session.h>
#include <analyze_window.h>

#include <mne/engine/engine.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <functional>
#include <memory>
#include <span>
#include <utility>
#include <vector>

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    mne::viz::Application application(mne::inspect_application_description());
    // Read-only: whatever registers a command that writes or analyses, now or later, the registry withholds it
    application.registry().set_admission(mne::inspect_admission);
    mne::AnalyzeSession session;
    const mne::AnalyzeCommands commands(application, session);
#if !defined(WASMBUILD)
    const mne::InspectCommands inspect(application, session);
#endif
    // Leave workers in the browser's four-thread pool for the application's jobs and the metadata scan.
    mne::InspectLibrarySession library([&application](std::function<void()> task) { application.post(std::move(task)); }, mne::kInspectBrowser ? 1 : 2);
    const mne::InspectLibraryCommands libraryCommands(application, library);
    // Files and subject folders given are opened once the window runs; the frame reads its options
    mne::AnalyzeCommandLine line = mne::analyze_command_line(std::span<char* const>(argv, static_cast<std::size_t>(argc)));
    std::vector<char*> frameArgv = line.frame_argv();
    // The window lives as long as the session it follows; each frame (window, headless, --registry-json) gets one, with
    // the library's view, which goes after the window
    std::unique_ptr<mne::InspectLibraryView> libraryView;
    std::unique_ptr<mne::AnalyzeWindow> window;
    const int code = application.run(static_cast<int>(frameArgv.size()), frameArgv.data(), mne::viz::application_backends(), [&](mne::viz::ApplicationFrame& frame) {
        window.reset();
        libraryView.reset();
        libraryView = std::make_unique<mne::InspectLibraryView>(frame, application, library);
        mne::AnalyzeWindowProfile profile = mne::inspect_window_profile();
        profile.extension = libraryView.get();
        window = std::make_unique<mne::AnalyzeWindow>(frame, application, session, std::move(profile));
        if (!line.paths.empty()) {
            application.post([&window, paths = std::exchange(line.paths, {})]() {
                if (window) {
                    window->open_paths(paths);
                }
            });
        }
    });
    window.reset();
    libraryView.reset();
    return code;
}
