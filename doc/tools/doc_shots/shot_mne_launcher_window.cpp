//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     shot_mne_launcher_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 *
 * @brief    Renderer for the `mne_launcher_window` shot kind: MNE Launcher's window on a local catalog, driven by its
 *           commands and drawn without a host.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "shot_mne_launcher_window.h"

#include "shot_runner.h"

#include <launcher_session.h>
#include <launcher_window.h>

#include <mne/base/base.h>
#include <mne/engine/engine.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace DOCSHOTS
{

namespace
{

std::int64_t now_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/** Runs the frame for @p duration, so posted commands run and panels slide in. */
void pump(mne::viz::ApplicationFrame& frame, std::chrono::milliseconds duration)
{
    const auto deadline = std::chrono::steady_clock::now() + duration;
    do {
        frame.update(now_ms());
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    } while (std::chrono::steady_clock::now() < deadline);
}

/** Runs the frame until the session read the status, at most @p limit. */
void settle(mne::viz::ApplicationFrame& frame, const mne::LauncherSession& session, std::chrono::milliseconds limit)
{
    const auto deadline = std::chrono::steady_clock::now() + limit;
    pump(frame, std::chrono::milliseconds(50));
    while (session.refreshing() && std::chrono::steady_clock::now() < deadline) {
        pump(frame, std::chrono::milliseconds(20));
    }
    pump(frame, std::chrono::milliseconds(100));
}

mne::JSONObject json_of(const QJsonObject& object)
{
    return mne::JSONDocument::from_json(QJsonDocument(object).toJson(QJsonDocument::Compact).toStdString()).object();
}

} // namespace

bool renderMneLauncherWindow(const ShotSpec& spec, const QString& outPath, bool& skipped, QString& err)
{
    skipped = false;
    QTemporaryDir dir;
    if (!dir.isValid()) {
        err = QStringLiteral("cannot create a temporary folder");
        return false;
    }
    // The local catalog: every component with its real name and description, signed with a throwaway key
    QString python = qEnvironmentVariable("MNE_CPP_TEST_PYTHON");
    if (python.isEmpty()) {
        // A Windows virtual environment supplies python.exe, while python3 can be a Store alias.
#ifdef Q_OS_WIN
        const QStringList interpreters{QStringLiteral("python"), QStringLiteral("python3")};
#else
        const QStringList interpreters{QStringLiteral("python3"), QStringLiteral("python")};
#endif
        for (const QString& name : interpreters) {
            python = QStandardPaths::findExecutable(name);
            if (!python.isEmpty()) {
                break;
            }
        }
    }
    if (python.isEmpty()) {
        skipped = true;
        err = QStringLiteral("Python 3 is needed for scripts/release/make_manifest.py demo");
        return false;
    }
    const QString channels = QDir(dir.path()).filePath(QStringLiteral("channels"));
    QProcess demo;
    demo.start(python, {QDir(QStringLiteral(MNE_DOC_SHOTS_LAUNCHER_REPO_ROOT)).filePath(QStringLiteral("scripts/release/make_manifest.py")), QStringLiteral("demo"),
                        QStringLiteral("--out"), channels, QStringLiteral("--installable"),
                        spec.setup.value(QStringLiteral("installable")).toString(QStringLiteral("runtime,launcher,mne_analyze,mne_browse,mne_inspect,tools")),
                        QStringLiteral("--installable-next"), spec.setup.value(QStringLiteral("installable_next")).toString(QStringLiteral("runtime"))});
    if (!demo.waitForFinished(120000) || demo.exitCode() != 0) {
        err = QStringLiteral("make_manifest.py demo failed: %1").arg(QString::fromUtf8(demo.readAllStandardError()));
        return false;
    }

    // The components lie where they would for the person, ~/Applications/MNE-CPP, in a home of the shot
    const std::filesystem::path root = mne::path_from_utf8(dir.path().toStdString()) / "Applications" / "MNE-CPP";
    struct HomeOfTheShot
    {
        QByteArray own = qgetenv("HOME");
        explicit HomeOfTheShot(const QString& home)
        {
            qputenv("HOME", home.toUtf8());
        }
        ~HomeOfTheShot()
        {
            qputenv("HOME", own);
        }
        HomeOfTheShot(const HomeOfTheShot&) = delete;
        HomeOfTheShot& operator=(const HomeOfTheShot&) = delete;
    } home(dir.path());
    mne::LauncherEnvironment environment = mne::LauncherEnvironment::detect(root, (mne::path_from_utf8(channels.toStdString()) / "{channel}" / "manifest.json").generic_string());
    environment.launcher.settings_file = mne::path_from_utf8(dir.path().toStdString()) / "settings" / "settings.json";
    environment.launcher.policy_files = {mne::path_from_utf8(channels.toStdString()) / "policy.json"};
    environment.launcher.launcher_version = "3.0.0";
    environment.open_url = [](const std::string&) {};
    for (const QJsonValue& client : spec.setup.value(QStringLiteral("clients")).toArray()) {
        if (const std::optional<mne::McpClient> known = mne::parse_mcp_client(client.toString().toStdString())) {
            std::error_code ec;
            std::filesystem::create_directories(mne::mcp_client_config_file(*known, environment.clients).parent_path(), ec);
            if (*known == mne::McpClient::ClaudeCode) {
                std::filesystem::create_directories(environment.clients.home / ".claude", ec);
            }
        }
    }

    // Downloads copy local files; a stalled one stops at its fraction until the shot is taken
    auto launcher = std::make_shared<mne::Launcher>(environment.launcher);
    auto stalled = std::make_shared<std::pair<std::string, double>>();
    auto stop = std::make_shared<std::atomic<bool>>(false);
    launcher->set_file_fetcher([stalled, stop](const std::string& url, const std::filesystem::path& part, const std::function<void(std::uint64_t)>& progress,
                                               const std::function<bool()>& cancelled) -> mne::Expected<void> {
        if (!stalled->first.empty() && url.find("/" + stalled->first + "-") != std::string::npos) {
            const std::uint64_t size = 6100000;
            progress(static_cast<std::uint64_t>(stalled->second * static_cast<double>(size)));
            while (!stop->load() && !(cancelled && cancelled())) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            return mne::fail(mne::ErrorCode::Cancelled, "stopped");
        }
        std::error_code ec;
        std::filesystem::copy_file(mne::path_from_utf8(url), part, std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) {
            return mne::fail(mne::ErrorCode::Io, "cannot copy {}: {}", url, ec.message());
        }
        progress(std::filesystem::file_size(part, ec));
        return {};
    });

    bool ok = true;
    {
        // The session outlives the application, as in mne_launcher_gui
        mne::LauncherSession session(environment, launcher);
        mne::viz::ApplicationDescription description = mne::launcher_application_description();
        mne::viz::Application application(description, mne::path_from_utf8(dir.path().toStdString()) / "settings" / "window");
        session.set_post([&application](std::function<void()> task) { application.post(std::move(task)); });
        if (!mne::register_launcher_commands(application, session)) {
            err = QStringLiteral("the launcher.* commands cannot be registered");
            return false;
        }
        mne::viz::ApplicationFrame::Options options;
        options.dark = spec.setup.value(QStringLiteral("dark")).toBool(false);
        std::unique_ptr<mne::LauncherWindow> owner;
        mne::viz::ApplicationFrame frame(application, options);
        owner = std::make_unique<mne::LauncherWindow>(frame, application, session);
        mne::LauncherWindow& window = *owner;
        frame.start();
        settle(frame, session, std::chrono::seconds(20));

        for (const QJsonValue& value : spec.setup.value(QStringLiteral("actions")).toArray()) {
            if (!ok) {
                break;
            }
            const QJsonObject action = value.toObject();
            if (action.contains(QStringLiteral("run")) || action.contains(QStringLiteral("start"))) {
                const bool wait = action.contains(QStringLiteral("run"));
                const std::string id = action.value(wait ? QStringLiteral("run") : QStringLiteral("start")).toString().toStdString();
                const mne::CommandOutcome done = application.run(id, json_of(action.value(QStringLiteral("params")).toObject()));
                if (!done) {
                    err = QStringLiteral("%1 failed: %2").arg(QString::fromStdString(id), QString::fromStdString(done.error().message));
                    ok = false;
                    break;
                }
                if (wait && (*done)["job"].is_string()) {
                    const std::string job = (*done)["job"].to_std_string();
                    for (int i = 0; i < 6000; ++i) {
                        const std::optional<mne::viz::JobStatus> status = application.job(job);
                        if (!status || status->state != mne::viz::JobState::Running) {
                            if (status && status->state != mne::viz::JobState::Done) {
                                err = QStringLiteral("%1 ended %2: %3").arg(QString::fromStdString(id), QString::fromStdString(std::string(mne::viz::job_state_name(status->state))),
                                                                            QString::fromStdString(status->error_message));
                                ok = false;
                            }
                            break;
                        }
                        pump(frame, std::chrono::milliseconds(10));
                    }
                }
                settle(frame, session, std::chrono::seconds(20));
            } else if (action.contains(QStringLiteral("stall"))) {
                *stalled = {action.value(QStringLiteral("stall")).toString().toStdString(), action.value(QStringLiteral("fraction")).toDouble(0.4)};
            } else if (action.contains(QStringLiteral("agents"))) {
                if (!session.set_agents(action.value(QStringLiteral("agents")).toBool())) {
                    err = QStringLiteral("the agent consent cannot be written");
                    ok = false;
                }
                pump(frame, std::chrono::milliseconds(100));
            } else if (action.contains(QStringLiteral("add_to"))) {
                const std::optional<mne::McpClient> client = mne::parse_mcp_client(action.value(QStringLiteral("add_to")).toString().toStdString());
                if (!client || !session.add_to_client(*client)) {
                    err = QStringLiteral("MNE-CPP cannot be added to %1").arg(action.value(QStringLiteral("add_to")).toString());
                    ok = false;
                }
                pump(frame, std::chrono::milliseconds(100));
            } else if (action.contains(QStringLiteral("chrome"))) {
                const std::string command = action.value(QStringLiteral("chrome")).toString().toStdString();
                if (!window.chrome_command(command)) {
                    err = QStringLiteral("the window has no command %1").arg(QString::fromStdString(command));
                    ok = false;
                }
                pump(frame, std::chrono::milliseconds(100));
            } else if (action.contains(QStringLiteral("menu"))) {
                pump(frame, std::chrono::milliseconds(50));
                // The figure draws its controls in a frame first; the screenshot draws them again
                static_cast<void>(frame.screenshot({}, spec.size.width(), spec.size.height(), 1.0));
                if (!window.catalog().open_menu(action.value(QStringLiteral("menu")).toString().toStdString())) {
                    err = QStringLiteral("no menu of %1").arg(action.value(QStringLiteral("menu")).toString());
                    ok = false;
                }
                pump(frame, std::chrono::milliseconds(100));
            } else if (action.contains(QStringLiteral("wait_s"))) {
                pump(frame, std::chrono::milliseconds(static_cast<std::int64_t>(action.value(QStringLiteral("wait_s")).toDouble() * 1000.0)));
            } else {
                err = QStringLiteral("unknown action %1").arg(QString::fromUtf8(QJsonDocument(action).toJson(QJsonDocument::Compact)));
                ok = false;
            }
        }

        if (ok) {
            for (const std::string& id : frame.shell().toasts()) {
                frame.shell().dismiss_toast(id);
            }
            // Panels slide in and toasts out with the frame clock
            pump(frame, std::chrono::milliseconds(600));
            const std::optional<mne::viz::Image> image = frame.screenshot(spec.setup.value(QStringLiteral("tile")).toString().toStdString(), spec.size.width(), spec.size.height(), 1.0);
            const std::vector<std::uint8_t> png = image ? mne::viz::png_of(*image, "MNE Launcher") : std::vector<std::uint8_t>{};
            QFile file(outPath);
            if (png.empty() || !file.open(QIODevice::WriteOnly) ||
                file.write(reinterpret_cast<const char*>(png.data()), static_cast<qint64>(png.size())) != static_cast<qint64>(png.size())) { // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): bytes
                err = QStringLiteral("cannot write %1").arg(outPath);
                ok = false;
            }
        }
        // A stalled download ends, and every job with it, before the window goes
        stop->store(true);
        for (const mne::viz::JobStatus& job : application.jobs()) {
            if (job.state == mne::viz::JobState::Running) {
                application.cancel_job(job.id);
                static_cast<void>(application.wait_job(job.id, std::chrono::seconds(10)));
            }
        }
        session.close();
    }
    return ok;
}

} // namespace DOCSHOTS
