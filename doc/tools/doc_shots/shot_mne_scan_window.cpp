//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     shot_mne_scan_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 *
 * @brief    Renderer for the `mne_scan_window` shot kind: the MNE Scan window on its acquisition service, driven by
 *           its own commands and drawn offscreen.
 */

#include "shot_mne_scan_window.h"

#include "shot_runner.h"

#include <scan_view.h>
#include <scan_window.h>

#include <mne/base/base.h>
#include <mne/viz/viz.h>

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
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

/** Runs the window's frame loop until @p done holds or @p timeout passes. */
bool pump(mne::ScanWindow& window, const std::function<bool()>& done, std::chrono::milliseconds timeout)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        window.update(now_ms());
        window.root().tick(now_ms());
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return done();
}

/** @return The MNE-sample-data folder: $MNE_DATA/MNE-sample-data, else resources/data/MNE-sample-data. */
std::filesystem::path sample_data()
{
    const QByteArray env = qgetenv("MNE_DATA");
    if (!env.isEmpty()) {
        const std::filesystem::path candidate = std::filesystem::path(env.toStdString()) / "MNE-sample-data";
        if (std::filesystem::exists(candidate / "MEG" / "sample" / "sample_audvis_raw.fif")) {
            return candidate;
        }
    }
    return std::filesystem::path(MNE_DOC_SHOTS_REPO_ROOT) / "resources" / "data" / "MNE-sample-data";
}

/** @return Whether every fact of @p wanted holds in the window. */
bool holds(mne::ScanWindow& window, const QJsonObject& wanted)
{
    const mne::JSONObject inspected = window.inspect();
    if (wanted.contains(QStringLiteral("step")) && window.step() != wanted.value(QStringLiteral("step")).toString().toStdString()) {
        return false;
    }
    if (wanted.contains(QStringLiteral("modality")) && window.modality() != wanted.value(QStringLiteral("modality")).toString().toStdString()) {
        return false;
    }
    if (wanted.contains(QStringLiteral("state")) && inspected["state"].to_string() != wanted.value(QStringLiteral("state")).toString().toStdString()) {
        return false;
    }
    for (const QJsonValue& tile : wanted.value(QStringLiteral("tiles")).toArray()) {
        const std::string id = tile.toString().toStdString();
        bool shown = false;
        for (const mne::JSONValue& entry : inspected["tiles"].to_array()) {
            shown = shown || (entry["id"].to_string() == id && entry.to_object().contains("view"));
        }
        if (!shown) {
            return false;
        }
    }
    // The Digitize step: "points" at least so many, every other fact equal
    const QJsonObject digitize = wanted.value(QStringLiteral("digitize")).toObject();
    for (auto it = digitize.begin(); it != digitize.end(); ++it) {
        const mne::JSONValue& value = inspected["digitize"][it.key().toStdString()];
        const bool met = it.value().isBool()     ? value.to_bool() == it.value().toBool()
                         : it.value().isString() ? value.to_string() == it.value().toString().toStdString()
                         : it.key() == QStringLiteral("points") ? value.to_double(-1.0) >= it.value().toDouble()
                                                                : value.to_double(-1.0) == it.value().toDouble();
        if (!met) {
            return false;
        }
    }
    if (wanted.contains(QStringLiteral("view"))) {
        const mne::ScanView* view = window.view(wanted.value(QStringLiteral("view")).toString().toStdString());
        if (view == nullptr) {
            return false;
        }
        const std::string key = wanted.value(QStringLiteral("key")).toString().toStdString();
        if (view->inspect()[key].to_double(0.0) <= wanted.value(QStringLiteral("above")).toDouble(0.0)) {
            return false;
        }
    }
    return true;
}

} // namespace

bool renderMneScanWindow(const ShotSpec& spec, const QString& outPath, bool& skipped, QString& err)
{
    skipped = false;
    // Private settings: no recent setups of the user, and only the service started here is found
    QTemporaryDir dir;
    if (!dir.isValid()) {
        err = QStringLiteral("cannot create a temporary folder");
        return false;
    }
    const QByteArray settings = qgetenv("MNE_CPP_SETTINGS_DIR");
    qputenv("MNE_CPP_SETTINGS_DIR", QDir(dir.path()).filePath(QStringLiteral("settings")).toUtf8());

    mne::ScanWindow::Options options;
    options.service.executable = std::filesystem::path(MNE_DOC_SHOTS_SCAN_SERVICE);
    options.service.arguments = {"--output", QDir(dir.path()).filePath(QStringLiteral("output")).toStdString()};
    options.service.name = "mne_doc_shots";
    options.resources = std::filesystem::path(MNE_DOC_SHOTS_REPO_ROOT) / "resources" / "mne_scan";
    options.sample_data = sample_data();
    options.host = "doc_shots";
    options.dark = spec.setup.value(QStringLiteral("dark")).toBool(false);

    bool ok = true;
    {
        mne::ScanWindow window(options);
        window.start();
        if (!pump(window, [&]() { return window.link().state() != mne::ScanServiceLink::State::Connecting && window.link().state() != mne::ScanServiceLink::State::Idle; }, std::chrono::seconds(60)) || window.link().state() != mne::ScanServiceLink::State::Connected) {
            err = QStringLiteral("the acquisition service did not start: %1").arg(QString::fromStdString(window.link().error()));
            ok = false;
        }
        // The window asks the service for its registry, presets and status once connected
        pump(window, []() { return false; }, std::chrono::milliseconds(1500));

        for (const QJsonValue& value : spec.setup.value(QStringLiteral("actions")).toArray()) {
            if (!ok) {
                break;
            }
            const QJsonObject action = value.toObject();
            if (action.contains(QStringLiteral("trigger"))) {
                window.trigger(action.value(QStringLiteral("trigger")).toString().toStdString());
                pump(window, []() { return false; }, std::chrono::milliseconds(100));
            } else if (action.contains(QStringLiteral("focus"))) {
                // A view taken in hand, as a click on it does: the tools act on it
                if (!window.shell().workspace().focus_tile(action.value(QStringLiteral("focus")).toString().toStdString())) {
                    err = QStringLiteral("no view %1").arg(action.value(QStringLiteral("focus")).toString());
                    ok = false;
                }
                pump(window, []() { return false; }, std::chrono::milliseconds(100));
            } else if (action.contains(QStringLiteral("apply"))) {
                // A tool used in the focused view, as ui.tool.apply does
                const std::string tool = action.value(QStringLiteral("apply")).toString().toStdString();
                const QByteArray params = QJsonDocument(action.value(QStringLiteral("params")).toObject()).toJson(QJsonDocument::Compact);
                const mne::viz::WorkbenchTile* tile = window.shell().workspace().tile(window.shell().workspace().layout().focused_tile());
                const auto done = tile != nullptr && tile->tools != nullptr
                                      ? tile->tools->apply_tool(tool, mne::JSONDocument::from_json(params.toStdString()).object())
                                      : std::expected<mne::JSONValue, std::string>(std::unexpected(std::string("the focused view has no tools")));
                if (!done) {
                    err = QStringLiteral("%1 failed: %2").arg(QString::fromStdString(tool), QString::fromStdString(done.error()));
                    ok = false;
                }
                pump(window, []() { return false; }, std::chrono::milliseconds(100));
            } else if (action.contains(QStringLiteral("wait_s"))) {
                pump(window, []() { return false; }, std::chrono::milliseconds(static_cast<std::int64_t>(action.value(QStringLiteral("wait_s")).toDouble() * 1000.0)));
            } else if (action.contains(QStringLiteral("wait_for"))) {
                const QJsonObject wanted = action.value(QStringLiteral("wait_for")).toObject();
                const auto timeout = std::chrono::milliseconds(static_cast<std::int64_t>(action.value(QStringLiteral("timeout_s")).toDouble(60.0) * 1000.0));
                if (!pump(window, [&]() { return holds(window, wanted); }, timeout)) {
                    err = QStringLiteral("timed out waiting for %1; the window is in step '%2', modality '%3', service '%4'")
                              .arg(QString::fromUtf8(QJsonDocument(wanted).toJson(QJsonDocument::Compact)), QString::fromStdString(window.step()),
                                   QString::fromStdString(window.modality()), QString::fromStdString(std::string(window.inspect()["state"].to_string())));
                    ok = false;
                }
            } else {
                err = QStringLiteral("unknown action %1").arg(QString::fromUtf8(QJsonDocument(action).toJson(QJsonDocument::Compact)));
                ok = false;
            }
        }

        if (ok) {
            for (const std::string& id : window.shell().toasts()) {
                window.shell().dismiss_toast(id);
            }
            // They slide out with the frame clock
            pump(window, []() { return false; }, std::chrono::milliseconds(600));
            const std::optional<mne::viz::Image> image = window.screenshot({}, spec.size.width(), spec.size.height(), 1.0);
            const std::vector<std::uint8_t> png = image ? mne::viz::png_of(*image, "MNE Scan") : std::vector<std::uint8_t>{};
            QFile file(outPath);
            if (png.empty() || !file.open(QIODevice::WriteOnly) ||
                file.write(reinterpret_cast<const char*>(png.data()), static_cast<qint64>(png.size())) != static_cast<qint64>(png.size())) { // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): bytes
                err = QStringLiteral("cannot write %1").arg(outPath);
                ok = false;
            }
        }
        if (window.link().state() == mne::ScanServiceLink::State::Connected && !window.link().call_now("scan.quit")) {
            qWarning("[mne_doc_shots] the acquisition service did not answer scan.quit");
        }
    }
    if (settings.isEmpty()) {
        qunsetenv("MNE_CPP_SETTINGS_DIR");
    } else {
        qputenv("MNE_CPP_SETTINGS_DIR", settings);
    }
    return ok;
}

} // namespace DOCSHOTS
