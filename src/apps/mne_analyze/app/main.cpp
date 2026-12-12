//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    mne_analyze 3.0: the window on the shared application frame in the backend chosen with --backend (qt or
 *           sdl), headless with --headless --control, its registry with --registry-json (D49, D50, D55); the files and subject folders given are opened.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_window.h"

#include <analyze_command_line.h>
#include <analyze_commands.h>
#include <analyze_session.h>

#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <memory>
#include <span>
#include <utility>
#include <vector>

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    mne::viz::Application application(mne::analyze_application_description());
    mne::AnalyzeSession session;
    const mne::AnalyzeCommands commands(application, session);
    // Files and subject folders given are opened once the window runs; the frame reads its options and a session
    mne::AnalyzeCommandLine line = mne::analyze_command_line(std::span<char* const>(argv, static_cast<std::size_t>(argc)));
    std::vector<char*> frameArgv = line.frame_argv();
    // The window lives as long as the session it follows; each frame (window, headless, --registry-json) gets one
    std::unique_ptr<mne::AnalyzeWindow> window;
    const int code = application.run(static_cast<int>(frameArgv.size()), frameArgv.data(), mne::viz::application_backends(), [&](mne::viz::ApplicationFrame& frame) {
        window.reset();
        window = std::make_unique<mne::AnalyzeWindow>(frame, application, session);
        if (!line.paths.empty()) {
            application.post([&window, paths = std::exchange(line.paths, {})]() {
                if (window) {
                    window->open_paths(paths);
                }
            });
        }
    });
    window.reset();
    return code;
}
