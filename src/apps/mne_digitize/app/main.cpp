//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    mne_digitize, MNE Digitize on the shared application frame in the backend chosen with --backend (qt or
 *           sdl), headless with --headless --control, its registry with --registry-json (D49, D50, D59).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <digitize_session.h>
#include <digitize_window.h>

#include <mne/base/base.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdio>
#include <memory>
#include <print>

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    mne::viz::Application application(mne::digitize_application_description());
    mne::DigitizeSession session;
    if (const mne::EngineExpected<void> registered = mne::register_digitize_commands(application, session); !registered) {
        std::println(stderr, "mne_digitize: the commands cannot be registered: {}", registered.error().message);
        return 1;
    }
    // The window lives as long as the session it follows; each frame (window, headless, --registry-json) gets one
    std::unique_ptr<mne::DigitizeWindow> window;
    const int code = application.run(argc, argv, mne::viz::application_backends(), [&](mne::viz::ApplicationFrame& frame) {
        window.reset();
        window = std::make_unique<mne::DigitizeWindow>(frame, application, session);
    });
    window.reset();
    // The digitizer closes before the application's history, which holds the session's states
    session.disconnect();
    return code;
}
