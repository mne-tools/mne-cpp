//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     shot_mne_analyze_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 *
 * @brief    Renderer for the `mne_analyze_window` shot kind: the MNE Analyze window driven by its own commands and
 *           drawn offscreen.
 */

#include "shot_mne_analyze_window.h"

#include "shot_runner.h"

#include <analyze_commands.h>
#include <analyze_session.h>
#include <analyze_window.h>

#include <mne/base/base.h>
#include <mne/engine/engine.h>
#include <mne/viz/viz.h>

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace DOCSHOTS
{

namespace
{

std::int64_t now_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/** Runs the frame until @p done holds or @p timeout passes. */
bool pump(mne::viz::ApplicationFrame& frame, const std::function<bool()>& done, std::chrono::milliseconds timeout)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        frame.update(now_ms());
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
        if (std::filesystem::exists(candidate / "MEG" / "sample" / "sample_audvis-ave.fif")) {
            return candidate;
        }
    }
    return std::filesystem::path(MNE_DOC_SHOTS_REPO_ROOT) / "resources" / "data" / "MNE-sample-data";
}

/** @return @p object as the JSON of mne_base; a file or folder parameter in "{tmp}/" goes to @p temporary, another
 *  relative one is resolved against the repository. */
mne::JSONObject json_of(QJsonObject object, const QString& temporary)
{
    for (const char* key : {"file", "folder", "measurement", "source_space", "bem_solution", "forward", "covariance", "subjects_dir"}) {
        const QString name = QString::fromLatin1(key);
        const QString path = object.value(name).toString();
        if (path.startsWith(QLatin1String("{tmp}/"))) {
            object.insert(name, QDir(temporary).filePath(path.mid(6)));
        } else if (!path.isEmpty() && QDir::isRelativePath(path)) {
            object.insert(name, QDir(QStringLiteral(MNE_DOC_SHOTS_REPO_ROOT)).filePath(path));
        }
    }
    return mne::JSONDocument::from_json(QJsonDocument(object).toJson(QJsonDocument::Compact).toStdString()).object();
}

/** A host without a toolkit for undocked tiles: its windows are drawn offscreen, beside the main window, on a
 *  second screen. */
class OffscreenWindows : public mne::viz::WorkbenchHost
{
public:
    /** The surface of a window; the shots draw it when they are taken. */
    struct Surface : public mne::viz::RenderSurface
    {
        void request_update() override
        {
        }

        std::int64_t now_ms() const override
        {
            return DOCSHOTS::now_ms();
        }
    };

    ~OffscreenWindows() override
    {
        for (auto& [id, window] : m_windows) {
            window.first->attach(nullptr);
        }
    }

    bool is_open() const override
    {
        return true;
    }

    const std::string& error() const override
    {
        return m_error;
    }

    std::string renderer_name() const override
    {
        return "offscreen";
    }

    bool native_menus() const override
    {
        return false;
    }

    void set_menus(const std::vector<mne::viz::MenuItemDescription>& /*menus*/) override
    {
    }

    int run(mne::viz::RenderSurfaceClient& /*root*/, const std::function<void(std::int64_t)>& /*tick*/) override
    {
        return 0;
    }

    void close() override
    {
    }

    int open_window(mne::viz::RenderSurfaceClient& client, const std::string& /*title*/, int /*width*/, int /*height*/) override
    {
        const int id = m_next++;
        auto& window = m_windows[id];
        window = {&client, std::make_unique<Surface>()};
        client.attach(window.second.get());
        return id;
    }

    void close_window(int id) override
    {
        if (const auto it = m_windows.find(id); it != m_windows.end()) {
            it->second.first->attach(nullptr);
            m_windows.erase(it);
        }
    }

    std::vector<std::string> screens() const override
    {
        return {"Built-in Display", "Studio Display"};
    }

    void post(std::function<void()> task) override
    {
        task();
    }

    double last_frame_ms() const override
    {
        return 0.0;
    }

    std::int64_t frame_count() const override
    {
        return 0;
    }

    /** @return Whether a tile is in a window. */
    bool has_windows() const
    {
        return !m_windows.empty();
    }

private:
    std::string m_error;
    std::map<int, std::pair<mne::viz::RenderSurfaceClient*, std::unique_ptr<Surface>>> m_windows;
    int m_next = 1;
};

/** Copies @p image into @p canvas at (@p x, @p y) with a thin frame, as a window on a screen. */
void place_window(mne::viz::Image& canvas, const mne::viz::Image& image, int x, int y, mne::viz::Color frame)
{
    const auto put = [&canvas](int px, int py, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
        if (px < 0 || py < 0 || px >= canvas.width || py >= canvas.height) {
            return;
        }
        const std::size_t at = (static_cast<std::size_t>(py) * static_cast<std::size_t>(canvas.width) + static_cast<std::size_t>(px)) * 4;
        canvas.rgba[at] = r;
        canvas.rgba[at + 1] = g;
        canvas.rgba[at + 2] = b;
        canvas.rgba[at + 3] = 255;
    };
    for (int py = -1; py <= image.height; ++py) {
        for (int px = -1; px <= image.width; ++px) {
            if (px < 0 || py < 0 || px == image.width || py == image.height) {
                put(x + px, y + py, frame.r, frame.g, frame.b);
                continue;
            }
            const std::size_t at = (static_cast<std::size_t>(py) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(px)) * 4;
            put(x + px, y + py, image.rgba[at], image.rgba[at + 1], image.rgba[at + 2]);
        }
    }
}

/** @return The main window and the windows of the undocked tiles side by side, as on two screens. */
std::optional<mne::viz::Image> desktop_shot(mne::viz::ApplicationFrame& frame, int width, int height)
{
    const bool dark = frame.theme().is_dark;
    const mne::viz::Color desk = dark ? mne::viz::Color{14, 18, 26} : mne::viz::Color{196, 204, 214};
    const mne::viz::Color bezel = dark ? mne::viz::Color{4, 6, 10} : mne::viz::Color{120, 128, 140};
    const mne::viz::Color border = dark ? mne::viz::Color{70, 80, 96} : mne::viz::Color{150, 158, 170};
    mne::viz::Image canvas = mne::viz::Image::transparent(width, height);
    const int split = width * 64 / 100;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const mne::viz::Color c = std::abs(x - split) <= 5 ? bezel : desk;
            const std::size_t at = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4;
            canvas.rgba[at] = c.r;
            canvas.rgba[at + 1] = c.g;
            canvas.rgba[at + 2] = c.b;
            canvas.rgba[at + 3] = 255;
        }
    }
    const int margin = 20;
    const std::optional<mne::viz::Image> main = frame.screenshot({}, split - 6 - 2 * margin, height - 2 * margin, 1.0);
    if (!main) {
        return std::nullopt;
    }
    place_window(canvas, *main, margin, margin, border);
    int y = margin + 40;
    for (const mne::viz::TileLayout::ParkedTile& undocked : frame.workspace().layout().detached()) {
        const int w = width - split - 6 - 2 * margin;
        const int h = std::min(height - y - margin, w * 5 / 4);
        if (const std::optional<mne::viz::Image> window = frame.screenshot(undocked.tile, w, h, 1.0)) {
            place_window(canvas, *window, split + 6 + margin, y, border);
            y += h + margin;
        }
    }
    return canvas;
}

} // namespace

bool renderMneAnalyzeWindow(const ShotSpec& spec, const QString& outPath, bool& skipped, QString& err)
{
    AnalyzeWindowShotProfile analyze;
    analyze.description = mne::analyze_application_description();
    return renderAnalyzeProfileWindow(spec, outPath, skipped, err, analyze);
}

bool renderAnalyzeProfileWindow(const ShotSpec& spec, const QString& outPath, bool& skipped, QString& err, const AnalyzeWindowShotProfile& profile)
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
        mne::viz::Application application(profile.description, std::filesystem::path(QDir(dir.path()).filePath(QStringLiteral("settings")).toStdString()));
        mne::AnalyzeSession session;
        // The profile's commands, and what it withholds, before MNE Analyze's register
        std::shared_ptr<void> extra = profile.setup ? profile.setup(application, session) : nullptr;
        const mne::AnalyzeCommands commands(application, session, sample_data());
        mne::viz::ApplicationFrame::Options options;
        options.dark = spec.setup.value(QStringLiteral("dark")).toBool(false);
        // The window outlives its frame, as in mne_analyze: the frame lets go of the window's views when it goes; what
        // the profile adds to the window outlives both
        std::shared_ptr<void> extension;
        std::unique_ptr<mne::AnalyzeWindow> owner;
        mne::viz::ApplicationFrame frame(application, options);
        mne::AnalyzeWindowProfile windowProfile = profile.window;
        if (profile.extend) {
            extension = profile.extend(frame, application, extra, windowProfile);
        }
        owner = std::make_unique<mne::AnalyzeWindow>(frame, application, session, windowProfile);
        mne::AnalyzeWindow& window = *owner;
        frame.start();
        // Windows for undocked tiles (ui.tiles.undock), drawn beside the main window
        OffscreenWindows windows;
        if (spec.setup.value(QStringLiteral("windows")).toBool(false)) {
            frame.window_layout().set_host(&windows);
        }
        pump(frame, []() { return false; }, std::chrono::milliseconds(100));

        for (const QJsonValue& value : spec.setup.value(QStringLiteral("actions")).toArray()) {
            if (!ok) {
                break;
            }
            const QJsonObject action = value.toObject();
            if (action.contains(QStringLiteral("run"))) {
                const std::string id = action.value(QStringLiteral("run")).toString().toStdString();
                const mne::CommandOutcome done = application.run(id, json_of(action.value(QStringLiteral("params")).toObject(), dir.path()));
                if (!done) {
                    err = QStringLiteral("%1 failed: %2").arg(QString::fromStdString(id), QString::fromStdString(done.error().message));
                    ok = false;
                }
                pump(frame, []() { return false; }, std::chrono::milliseconds(100));
            } else if (action.contains(QStringLiteral("drop"))) {
                // Files dropped on the window, as from the file manager; relative ones against the repository
                std::vector<std::filesystem::path> files;
                for (const QJsonValue& file : action.value(QStringLiteral("drop")).toArray()) {
                    const QString name = file.toString();
                    files.emplace_back((QDir::isRelativePath(name) ? QDir(QStringLiteral(MNE_DOC_SHOTS_REPO_ROOT)).filePath(name) : name).toStdString());
                }
                if (!frame.drop_files(files)) {
                    err = QStringLiteral("the window takes no dropped files");
                    ok = false;
                }
                pump(frame, []() { return false; }, std::chrono::milliseconds(100));
            } else if (action.contains(QStringLiteral("tool"))) {
                // A tool beside the shots' program, e.g. writing the data the shot opens
                std::vector<std::string> args;
                for (const QJsonValue& arg : action.value(QStringLiteral("args")).toArray()) {
                    const QString text = arg.toString();
                    const QString resolved = text.startsWith(QLatin1String("{tmp}/")) ? QDir(dir.path()).filePath(text.mid(6))
                                                                                      : (text.startsWith(QLatin1String("resources/")) ? QDir(QStringLiteral(MNE_DOC_SHOTS_REPO_ROOT)).filePath(text) : text);
                    args.push_back(resolved.toStdString());
                }
                const std::string tool = action.value(QStringLiteral("tool")).toString().toStdString();
                std::filesystem::path program = mne::executable_dir() / tool;
#ifdef MNE_DOC_SHOTS_TOOLS_DIR
                // The tools of a build tree lie in its folder of programs, not beside the shots' program
                if (std::error_code missing; !std::filesystem::exists(program, missing)) {
                    program = std::filesystem::path(MNE_DOC_SHOTS_TOOLS_DIR) / tool;
                }
#endif
                const mne::ProcessResult result = mne::run_process(program, args);
                if (!result.ok()) {
                    err = QStringLiteral("%1 failed (%2): %3").arg(QString::fromStdString(tool)).arg(result.exit_code).arg(QString::fromStdString(result.error + result.std_err));
                    ok = false;
                }
            } else if (action.contains(QStringLiteral("chrome"))) {
                const std::string command = action.value(QStringLiteral("chrome")).toString().toStdString();
                if (!window.chrome_command(command)) {
                    err = QStringLiteral("the window has no command %1").arg(QString::fromStdString(command));
                    ok = false;
                }
                pump(frame, []() { return false; }, std::chrono::milliseconds(100));
            } else if (action.contains(QStringLiteral("trigger"))) {
                // A control of the window's chrome as a click on it, e.g. "arrange.open" for the layout popover
                frame.trigger(action.value(QStringLiteral("trigger")).toString().toStdString());
                pump(frame, []() { return false; }, std::chrono::milliseconds(100));
            } else if (action.contains(QStringLiteral("wait_s"))) {
                pump(frame, []() { return false; }, std::chrono::milliseconds(static_cast<std::int64_t>(action.value(QStringLiteral("wait_s")).toDouble() * 1000.0)));
            } else if (action.value(QStringLiteral("wait_for")).toString() == QLatin1String("estimate")) {
                if (!pump(frame, [&]() { return window.brain().estimate_shown(); }, std::chrono::seconds(60))) {
                    err = QStringLiteral("the source estimate did not appear on the cortex");
                    ok = false;
                }
            } else if (action.value(QStringLiteral("wait_for")).toString() == QLatin1String("jobs")) {
                // The long commands end, and their results are applied
                const auto running = [&application]() {
                    return std::ranges::any_of(application.jobs(), [](const mne::viz::JobStatus& job) { return job.state == mne::viz::JobState::Running; });
                };
                if (!pump(frame, [&]() { return !running(); }, std::chrono::seconds(300))) {
                    err = QStringLiteral("the jobs did not end");
                    ok = false;
                }
                for (const mne::viz::JobStatus& job : application.jobs()) {
                    if (job.state == mne::viz::JobState::Failed) {
                        err = QStringLiteral("%1 failed: %2").arg(QString::fromStdString(job.label), QString::fromStdString(job.error_message));
                        ok = false;
                    }
                }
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
            pump(frame, []() { return false; }, std::chrono::milliseconds(600));
            const std::string tile = spec.setup.value(QStringLiteral("tile")).toString().toStdString();
            const std::optional<mne::viz::Image> image = tile.empty() && windows.has_windows() ? desktop_shot(frame, spec.size.width(), spec.size.height())
                                                                                               : frame.screenshot(tile, spec.size.width(), spec.size.height(), 1.0);
            const std::vector<std::uint8_t> png = image ? mne::viz::png_of(*image, profile.window.title) : std::vector<std::uint8_t>{};
            QFile file(outPath);
            if (png.empty() || !file.open(QIODevice::WriteOnly) ||
                file.write(reinterpret_cast<const char*>(png.data()), static_cast<qint64>(png.size())) != static_cast<qint64>(png.size())) { // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): bytes
                err = image ? QStringLiteral("cannot write %1").arg(outPath) : QStringLiteral("the window has no tile '%1'").arg(QString::fromStdString(tile));
                ok = false;
            }
        }
        // The windows close and their tiles dock before the window goes
        frame.window_layout().set_host(nullptr);
    }
    return ok;
}

} // namespace DOCSHOTS
