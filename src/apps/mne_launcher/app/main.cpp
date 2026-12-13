//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    mne_launcher_gui, MNE Launcher's window ("MNE-CPP") on the shared application frame (SDL backend) with
 *           its icon in the menu bar or tray, headless with --headless --control, its registry with --registry-json,
 *           and its background process with --background (T28.3, T28.4, D63).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <launcher_session.h>
#include <launcher_window.h>

#include <mne/base/base.h>
#include <mne/viz/viz.h>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <memory>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

std::atomic<bool> g_interrupted{false};

extern "C" void on_launcher_signal(int /*signal*/)
{
    g_interrupted.store(true);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    // MNE Launcher's own options; the rest is the frame's (--backend, --headless, --control, ...)
    bool background = false;
    bool tray = true;
    bool settings = false;
    bool restart = false;
    std::string root;
    std::string manifest;
    std::vector<char*> rest{argv[0]};
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument = argv[i];
        if (argument == "--background") {
            background = true;
        } else if (argument == "--no-tray") {
            tray = false;
        } else if (argument == "--settings") {
            settings = true;
        } else if (argument == "--restart") {
            restart = true;
        } else if ((argument == "--root" || argument == "--manifest") && i + 1 < argc) {
            (argument == "--root" ? root : manifest) = argv[++i];
        } else {
            rest.push_back(argv[i]);
        }
    }
    const mne::LauncherEnvironment environment = mne::LauncherEnvironment::detect(mne::path_from_utf8(root), manifest);
    if (background) {
#if defined(_WIN32)
        // Started at login by the Run key: no console window stays open
        FreeConsole();
#endif
        std::signal(SIGINT, on_launcher_signal);
        std::signal(SIGTERM, on_launcher_signal);
        mne::LauncherBackgroundService::Options options;
        options.environment = environment;
        options.version = MNE_CPP_VERSION;
        return mne::run_launcher_background(options, tray ? mne::viz::application_trays() : std::span<const mne::viz::TrayBackend>(), g_interrupted);
    }

    // The session outlives the application: its jobs end before it
    mne::LauncherSession session(environment);
    mne::viz::Application application(mne::launcher_application_description());
    session.set_post([&application](std::function<void()> task) { application.post(std::move(task)); });
    if (const mne::EngineExpected<void> registered = mne::register_launcher_commands(application, session); !registered) {
        std::println(stderr, "mne_launcher_gui: the commands cannot be registered: {}", registered.error().message);
        return 1;
    }
    // A version of the launcher staged by the last update is used from now on; after "Update and restart" once the
    // launcher that asked for it has ended (at most 10 s)
    auto applied = session.launcher()->apply_staged_update();
    for (int waited = 0; restart && !applied && applied.error().code == "application_running" && waited < 100; ++waited) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        applied = session.launcher()->apply_staged_update();
    }
    if (applied && applied->has_value()) {
        std::println(stderr, "mne_launcher_gui: switched to MNE-CPP {}, staged by the last update", **applied);
    }
    // Without a window (agents start it with --headless) there is no icon either
    const bool headless = std::ranges::any_of(rest, [](const char* argument) { return std::string_view(argument) == "--headless"; });
    const std::span<const mne::viz::TrayBackend> trays = headless ? std::span<const mne::viz::TrayBackend>() : mne::viz::application_trays();
    std::unique_ptr<mne::LauncherWindow> window;
    const int code = application.run(static_cast<int>(rest.size()), rest.data(), mne::viz::application_backends(), [&](mne::viz::ApplicationFrame& frame) {
        window.reset();
        window = std::make_unique<mne::LauncherWindow>(frame, application, session, trays);
        if (settings) {
            window->chrome_command("rail.settings");
        }
    });
    // MNE-CPP stays in the menu bar when its window closes and the background process is on: it takes the icon over
    if (window) {
        window->leave();
    }
    window.reset();
    session.close();
    return code;
}
