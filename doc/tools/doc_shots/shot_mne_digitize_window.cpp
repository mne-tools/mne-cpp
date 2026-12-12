//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     shot_mne_digitize_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 *
 * @brief    Renderer for the `mne_digitize_window` shot kind: the MNE Digitize window, driven by its commands and drawn
 *           offscreen.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "shot_mne_digitize_window.h"

#include "shot_runner.h"

#include <digitize_session.h>
#include <digitize_window.h>

#include <mne/base/base.h>
#include <mne/engine/engine.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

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

/** @return A path of the setup: "{tmp}/..." in @p temporary, another relative one in the repository. */
QString resolved(const QString& path, const QString& temporary)
{
    if (path.startsWith(QLatin1String("{tmp}"))) {
        return QDir(temporary).filePath(path.mid(6));
    }
    if (!path.isEmpty() && QDir::isRelativePath(path)) {
        return QDir(QStringLiteral(MNE_DOC_SHOTS_DIGITIZE_REPO_ROOT)).filePath(path);
    }
    return path;
}

/** @return @p object as the JSON of mne_base, with its paths resolved; @p missing lists files of the setup that are not there. */
mne::JSONObject json_of(QJsonObject object, const QString& temporary, QStringList& missing)
{
    for (const QString key : {QStringLiteral("file"), QStringLiteral("head"), QStringLiteral("surface"), QStringLiteral("trans"), QStringLiteral("root")}) {
        if (object.contains(key)) {
            const QString path = resolved(object.value(key).toString(), temporary);
            object.insert(key, path);
            if (!path.startsWith(temporary) && key != QStringLiteral("root") && !QFile::exists(path)) {
                missing.append(path);
            }
        }
    }
    return mne::JSONDocument::from_json(QJsonDocument(object).toJson(QJsonDocument::Compact).toStdString()).object();
}

} // namespace

bool renderMneDigitizeWindow(const ShotSpec& spec, const QString& outPath, bool& skipped, QString& err)
{
    skipped = false;
    // Private settings: no recent sessions of the user
    QTemporaryDir dir;
    if (!dir.isValid()) {
        err = QStringLiteral("cannot create a temporary folder");
        return false;
    }
    bool ok = true;
    {
        // The icon from the repository: mne_doc_shots does not lie beside the resources of the applications
        mne::viz::ApplicationDescription description = mne::digitize_application_description();
        description.icon = std::filesystem::path(MNE_DOC_SHOTS_DIGITIZE_REPO_ROOT) / "resources" / "mne_digitize" / "images" / "mne_digitize_logo_128.png";
        mne::viz::Application application(description, std::filesystem::path(QDir(dir.path()).filePath(QStringLiteral("settings")).toStdString()));
        mne::DigitizeSession session;
        if (!mne::register_digitize_commands(application, session)) {
            err = QStringLiteral("the digitize.* commands cannot be registered");
            return false;
        }
        mne::viz::ApplicationFrame::Options options;
        options.dark = spec.setup.value(QStringLiteral("dark")).toBool(false);
        // The window outlives its frame, as in mne_digitize: the frame lets go of the window's views when it goes
        std::unique_ptr<mne::DigitizeWindow> owner;
        mne::viz::ApplicationFrame frame(application, options);
        owner = std::make_unique<mne::DigitizeWindow>(frame, application, session);
        mne::DigitizeWindow& window = *owner;
        frame.start();
        pump(frame, std::chrono::milliseconds(100));

        for (const QJsonValue& value : spec.setup.value(QStringLiteral("actions")).toArray()) {
            if (!ok) {
                break;
            }
            const QJsonObject action = value.toObject();
            if (action.contains(QStringLiteral("run"))) {
                const std::string id = action.value(QStringLiteral("run")).toString().toStdString();
                QStringList missing;
                const mne::JSONObject params = json_of(action.value(QStringLiteral("params")).toObject(), dir.path(), missing);
                if (!missing.isEmpty()) {
                    // The MNE sample data is not there: the shot is skipped, not failed
                    skipped = true;
                    err = QStringLiteral("missing %1").arg(missing.join(QStringLiteral(", ")));
                    break;
                }
                const mne::CommandOutcome done = application.run(id, params);
                if (!done) {
                    err = QStringLiteral("%1 failed: %2").arg(QString::fromStdString(id), QString::fromStdString(done.error().message));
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
            } else if (action.contains(QStringLiteral("trigger"))) {
                // A control of the window's chrome as a click on it, e.g. "arrange.open" for the layout popover
                frame.trigger(action.value(QStringLiteral("trigger")).toString().toStdString());
                pump(frame, std::chrono::milliseconds(100));
            } else if (action.contains(QStringLiteral("wait_s"))) {
                pump(frame, std::chrono::milliseconds(static_cast<std::int64_t>(action.value(QStringLiteral("wait_s")).toDouble() * 1000.0)));
            } else {
                err = QStringLiteral("unknown action %1").arg(QString::fromUtf8(QJsonDocument(action).toJson(QJsonDocument::Compact)));
                ok = false;
            }
        }

        if (ok && !skipped) {
            for (const std::string& id : frame.shell().toasts()) {
                frame.shell().dismiss_toast(id);
            }
            // Panels slide in and toasts out with the frame clock
            pump(frame, std::chrono::milliseconds(600));
            const std::string tile = spec.setup.value(QStringLiteral("tile")).toString().toStdString();
            const std::optional<mne::viz::Image> image = frame.screenshot(tile, spec.size.width(), spec.size.height(), 1.0);
            const std::vector<std::uint8_t> png = image ? mne::viz::png_of(*image, "MNE Digitize") : std::vector<std::uint8_t>{};
            QFile file(outPath);
            if (png.empty() || !file.open(QIODevice::WriteOnly) ||
                file.write(reinterpret_cast<const char*>(png.data()), static_cast<qint64>(png.size())) != static_cast<qint64>(png.size())) { // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): bytes
                err = image ? QStringLiteral("cannot write %1").arg(outPath) : QStringLiteral("the window has no tile '%1'").arg(QString::fromStdString(tile));
                ok = false;
            }
        }
    }
    return ok;
}

} // namespace DOCSHOTS
