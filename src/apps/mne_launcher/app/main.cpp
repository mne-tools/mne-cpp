//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    mne_launcher_gui, MNE Launcher's window on the shared application frame (SDL backend), headless with
 *           --headless --control, its registry with --registry-json, and its background process with --background
 *           (T28.3, T28.4, D63).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <launcher_service.h>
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
#include <optional>
#include <print>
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

extern "C" void on_signal(int /*signal*/)
{
    g_interrupted.store(true);
}

/** The background process: the service with the tray icon of the backend, or a timer without one. */
int run_background(const mne::LauncherEnvironment& environment, bool tray)
{
#if defined(_WIN32)
    // Started at login by the Run key: no console window stays open
    FreeConsole();
#endif
    mne::LauncherBackgroundService::Options options;
    options.environment = environment;
    options.version = MNE_CPP_VERSION;
    mne::LauncherBackgroundService service(options);
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);

    std::unique_ptr<mne::viz::TrayIcon> icon;
    if (tray) {
        mne::viz::TrayIconOptions trayOptions;
        trayOptions.tooltip = "MNE Launcher";
        trayOptions.icon = mne::launcher_tray_image(false);
        for (const mne::viz::TrayBackend& backend : mne::viz::application_trays()) {
            if (backend.make != nullptr && (icon = backend.make(trayOptions))) {
                break;
            }
        }
    }
    // SIGTERM sets a flag: the sleep is cut into slices that look at it, still without CPU in between
    const mne::LauncherBackgroundService::Wait wait = [&icon](std::chrono::milliseconds timeout) -> std::optional<std::string> {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (!g_interrupted.load() && std::chrono::steady_clock::now() < deadline) {
            const auto slice = std::min<std::chrono::milliseconds>(std::chrono::milliseconds(icon ? 1000 : 250),
                                                                   std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()));
            if (icon) {
                if (std::optional<std::string> chosen = icon->wait(slice)) {
                    return chosen;
                }
            } else {
                std::this_thread::sleep_for(slice);
            }
        }
        return std::nullopt;
    };
    const auto menu_changed = [&icon](const std::vector<mne::BackgroundMenuItem>& items, const std::string& tooltip) {
        if (!icon) {
            return;
        }
        std::vector<mne::viz::TrayMenuItem> menu;
        bool updates = false;
        for (const mne::BackgroundMenuItem& item : items) {
            menu.push_back(mne::viz::TrayMenuItem{.id = item.id, .label = item.label, .enabled = item.enabled});
            updates = updates || (item.id == "updates" && item.enabled);
        }
        icon->set_menu(menu);
        icon->set_tooltip(tooltip);
        icon->set_icon(mne::launcher_tray_image(updates));
    };
    const int code = service.run(wait, menu_changed, g_interrupted);
    icon.reset();
    return code;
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
    std::string root;
    std::string manifest;
    std::vector<char*> rest{argv[0]};
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument = argv[i];
        if (argument == "--background") {
            background = true;
        } else if (argument == "--no-tray") {
            tray = false;
        } else if ((argument == "--root" || argument == "--manifest") && i + 1 < argc) {
            (argument == "--root" ? root : manifest) = argv[++i];
        } else {
            rest.push_back(argv[i]);
        }
    }
    const mne::LauncherEnvironment environment = mne::LauncherEnvironment::detect(mne::path_from_utf8(root), manifest);
    if (background) {
        return run_background(environment, tray);
    }

    // The session outlives the application: its jobs end before it
    mne::LauncherSession session(environment);
    mne::viz::Application application(mne::launcher_application_description());
    session.set_post([&application](std::function<void()> task) { application.post(std::move(task)); });
    if (const mne::EngineExpected<void> registered = mne::register_launcher_commands(application, session); !registered) {
        std::println(stderr, "mne_launcher_gui: the commands cannot be registered: {}", registered.error().message);
        return 1;
    }
    // A version of the launcher staged by the last update is used from now on
    if (auto applied = session.launcher()->apply_staged_update(); applied && applied->has_value()) {
        std::println(stderr, "mne_launcher_gui: MNE Launcher {} was staged by the last update and is used from the next start", **applied);
    }
    std::unique_ptr<mne::LauncherWindow> window;
    const int code = application.run(static_cast<int>(rest.size()), rest.data(), mne::viz::application_backends(), [&](mne::viz::ApplicationFrame& frame) {
        window.reset();
        window = std::make_unique<mne::LauncherWindow>(frame, application, session);
    });
    window.reset();
    session.close();
    return code;
}
