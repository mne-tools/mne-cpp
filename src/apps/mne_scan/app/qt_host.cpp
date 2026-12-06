//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     qt_host.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The Qt host of the MNE Scan window.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "qt_host.h"

#include "headless.h"

#include <mne/base/base.h>
#include <mne/viz/backends/qt/viz_qt.h>
#include <mne/viz/viz.h>
#include <scan_window.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>
#include <QCloseEvent>
#include <QIcon>
#include <QTimer>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdio>
#include <format>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** The main window: asks the Scan window before it closes, so a recording is never stopped silently. */
class ScanMainWindow : public viz::qt::WorkbenchWindow
{
public:
    explicit ScanMainWindow(ScanWindow& window)
    : m_window(window)
    {
    }

    /** Closes without asking again, after the operator decided in the window's dialog. */
    void close_now()
    {
        m_decided = true;
        close();
    }

protected:
    void closeEvent(QCloseEvent* event) override
    {
        if (m_decided || m_window.request_close()) {
            event->accept();
        } else {
            event->ignore();
        }
    }

private:
    ScanWindow& m_window;
    bool m_decided = false;
};

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

int mne::run_qt_window(int argc, char* argv[])
{
    ScanWindowArguments arguments = parse_scan_window_arguments(argc, argv, "qt");
    if (arguments.help || !arguments.error.empty()) {
        if (!arguments.error.empty()) {
            std::fputs(std::format("mne_scan: {}\n", arguments.error).c_str(), stderr);
        }
        std::fputs(scan_window_usage("mne_scan").c_str(), arguments.help ? stdout : stderr);
        if (arguments.help) {
            // The service's options follow the window's
            std::fputs("\n", stdout);
            return run_headless(argc, argv);
        }
        return ScanExitUsage;
    }
    if (arguments.options.service.executable.empty()) {
        // This executable is the service too: mne_scan --headless --control
        arguments.options.service.executable = executable_dir() / std::filesystem::path(argv[0]).filename();
    }

    QApplication app(argc, argv);
    QApplication::setApplicationName("MNE Scan");
    const std::filesystem::path icon = resource_path("mne_scan/images/mne_scan_logo_128.png");
    QApplication::setWindowIcon(QIcon(QString::fromStdString(icon.string())));

    ScanWindow window(arguments.options);
    ScanMainWindow main(window);
    main.setWindowTitle("MNE Scan");
    main.setClient(&window.root());
    main.setMenus(window.menus());
    main.setCommandHandler([&window](const std::string& id) { window.trigger(id); });
    main.setWorkspace(&window.workspace());

    ScanWindow::HostHooks hooks;
    hooks.menus_changed = [&main, &window]() {
        main.setMenus(window.menus());
    };
    hooks.close = [&main]() {
        main.close_now();
    };
    window.set_host(hooks);
    window.start();

    main.resize(arguments.width, arguments.height);
    main.show();

    // The window advances with the host's frame clock; views ask for frames themselves
    const auto start = std::chrono::steady_clock::now();
    int frames = 0;
    ScanFrameStatistics statistics;
    double lastFrameMs = 0.0;
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, [&]() {
        window.update(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
        if (arguments.stats && main.view() != nullptr) {
            // Every frame is drawn, also unchanged ones; the time of the last one goes by what it showed
            if (const double ms = main.view()->lastFrameMs(); ms > 0.0 && ms != lastFrameMs) {
                lastFrameMs = ms;
                statistics.add(ms, window);
            }
            main.view()->update();
        }
        if (arguments.frames >= 0 && ++frames >= arguments.frames) {
            main.close_now();
        }
    });
    timer.start(16);
    const int result = QApplication::exec();
    if (arguments.stats) {
        std::fputs(statistics.summary("Qt host, QRhi (CPU: frame and recording)").c_str(), stdout);
    }
    return result;
}
