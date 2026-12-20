//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     shot_mne_browse_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 *
 * @brief    Renderer for the `mne_browse_window` shot kind: the MNE Browse window, driven by its browse.* commands
 *           and drawn offscreen.
 */

#include "shot_mne_browse_window.h"

#include "shot_runner.h"

#include <browse_commands.h>
#include <browse_session.h>
#include <browse_window.h>

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace DOCSHOTS
{

namespace
{

double now_ms()
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/** Runs the frame loop for @p duration. */
void pump(mne::viz::ApplicationFrame& frame, std::chrono::milliseconds duration)
{
    const auto deadline = std::chrono::steady_clock::now() + duration;
    while (std::chrono::steady_clock::now() < deadline) {
        frame.update(now_ms());
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

} // namespace

bool renderMneBrowseWindow(const ShotSpec& spec, const QString& outPath, bool& skipped, QString& err)
{
    skipped = false;
    // Private settings: no recent setups of the user
    QTemporaryDir dir;
    if (!dir.isValid()) {
        err = QStringLiteral("cannot create a temporary folder");
        return false;
    }

    // browse.sample.open finds the MNE sample data in $MNE_DATA, else in the resources of the repository
    const QByteArray data = qgetenv("MNE_DATA");
    if (data.isEmpty()) {
        qputenv("MNE_DATA", QByteArray(MNE_DOC_SHOTS_BROWSE_DATA));
    }

    bool ok = true;
    {
        mne::viz::Application application(mne::browse_application_description(), std::filesystem::path(QDir(dir.path()).filePath(QStringLiteral("settings")).toStdString()));
        mne::BrowseSession session;
        mne::BrowseCommands commands(application, session);
        // The window outlives its frame, as in mne_browse: the frame detaches the window's views when it goes
        std::unique_ptr<mne::BrowseWindow> window;
        // The menu bar drawn above the window, as the SDL host shows it on Windows and Linux
        mne::viz::ApplicationFrame frame(application, mne::viz::ApplicationFrame::Options{.drawn_menus = spec.setup.value(QStringLiteral("drawn_menus")).toBool(false)});
        window = std::make_unique<mne::BrowseWindow>(frame, application, session, commands);
        frame.start();
        frame.update(now_ms());
        if (spec.setup.value(QStringLiteral("dark")).toBool(false)) {
            (void)application.run("view.theme", mne::JSONObject{{"theme", "dark"}});
        }

        for (const QJsonValue& value : spec.setup.value(QStringLiteral("actions")).toArray()) {
            const QJsonObject action = value.toObject();
            if (action.contains(QStringLiteral("run"))) {
                const std::string id = action.value(QStringLiteral("run")).toString().toStdString();
                const QByteArray params = QJsonDocument(action.value(QStringLiteral("params")).toObject()).toJson(QJsonDocument::Compact);
                const mne::JSONDocument document = mne::JSONDocument::from_json(params.toStdString());
                const mne::CommandOutcome done = application.run(id, document.object());
                if (!done) {
                    err = QStringLiteral("%1 failed: %2").arg(QString::fromStdString(id), QString::fromStdString(done.error().message));
                    ok = false;
                    break;
                }
                pump(frame, std::chrono::milliseconds(50));
            } else if (action.contains(QStringLiteral("chrome"))) {
                const std::string command = action.value(QStringLiteral("chrome")).toString().toStdString();
                if (!window->chrome_command(command)) {
                    err = QStringLiteral("unknown window control %1").arg(QString::fromStdString(command));
                    ok = false;
                    break;
                }
                pump(frame, std::chrono::milliseconds(50));
            } else if (action.contains(QStringLiteral("trigger"))) {
                // A control of the window's chrome as a click on it, e.g. "arrange.open" for the layout popover
                frame.trigger(action.value(QStringLiteral("trigger")).toString().toStdString());
                pump(frame, std::chrono::milliseconds(50));
            } else if (action.contains(QStringLiteral("menu"))) {
                // A menu of the drawn menu bar, opened as a click on its title does
                auto* root = dynamic_cast<mne::viz::WorkbenchRoot*>(&frame.root());
                if (root == nullptr || !root->open_menu(action.value(QStringLiteral("menu")).toString().toStdString())) {
                    err = QStringLiteral("no menu %1 in the drawn menu bar").arg(action.value(QStringLiteral("menu")).toString());
                    ok = false;
                    break;
                }
                pump(frame, std::chrono::milliseconds(50));
            } else if (action.contains(QStringLiteral("wait_s"))) {
                pump(frame, std::chrono::milliseconds(static_cast<std::int64_t>(action.value(QStringLiteral("wait_s")).toDouble() * 1000.0)));
            } else {
                err = QStringLiteral("unknown action %1").arg(QString::fromUtf8(QJsonDocument(action).toJson(QJsonDocument::Compact)));
                ok = false;
                break;
            }
        }

        if (ok) {
            for (const std::string& id : frame.shell().toasts()) {
                frame.shell().dismiss_toast(id);
            }
            // The overview bar of the whole recording is computed on a thread of its own: the shot shows it done
            const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(120);
            while (session.is_open() && !window->traces().overview_ready() && std::chrono::steady_clock::now() < until) {
                pump(frame, std::chrono::milliseconds(50));
            }
            // Side panels slide in and toasts out with the frame clock
            pump(frame, std::chrono::milliseconds(700));
            const std::string tile = spec.setup.value(QStringLiteral("tile")).toString().toStdString();
            const std::optional<mne::viz::Image> image = frame.screenshot(tile, spec.size.width(), spec.size.height(), 1.0);
            const std::vector<std::uint8_t> png = image ? mne::viz::png_of(*image, "MNE Browse") : std::vector<std::uint8_t>{};
            QFile file(outPath);
            if (png.empty() || !file.open(QIODevice::WriteOnly) ||
                file.write(reinterpret_cast<const char*>(png.data()), static_cast<qint64>(png.size())) != static_cast<qint64>(png.size())) { // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): bytes
                err = QStringLiteral("cannot write %1").arg(outPath);
                ok = false;
            }
        }
    }
    if (data.isEmpty()) {
        qunsetenv("MNE_DATA");
    }
    return ok;
}

} // namespace DOCSHOTS
