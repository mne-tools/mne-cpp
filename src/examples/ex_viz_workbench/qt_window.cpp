//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     qt_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ex_viz_workbench --qt: a screen of the workbench in a Qt window with native menus.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "qt_window.h"

#include <mne/viz/backends/qt/viz_qt.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>
#include <QTimer>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

namespace
{

/** @return A menu entry that runs a command. */
MenuItemDescription entry(std::string id, std::string label, std::string shortcut)
{
    MenuItemDescription item;
    item.id = std::move(id);
    item.label = std::move(label);
    item.shortcut = std::move(shortcut);
    return item;
}

/** @return A top-level menu. */
MenuItemDescription menu(std::string label, std::vector<MenuItemDescription> children)
{
    MenuItemDescription item;
    item.label = std::move(label);
    item.children = std::move(children);
    return item;
}

} // namespace

namespace workbench_example
{

int run_qt_window(Screen which, bool dark, int frames, const std::filesystem::path& data)
{
    int argc = 1;
    char name[] = "ex_viz_workbench";
    char* argv[] = {name, nullptr};
    QApplication app(argc, argv);

    const Theme theme = dark ? Theme::dark() : Theme::light();
    std::unique_ptr<ScanScreen> screen = make_screen(which, theme, data, true);
    WorkbenchShell& shell = screen->shell();

    //! [workbench_window_usage]
    // The workbench fills a Qt window; its menus are native, the commands go back to the workbench
    qt::WorkbenchWindow window;
    window.setClient(&shell);
    window.setMenus({menu("File", {entry("palette.open", "Command palette", "Ctrl+K")}),
                     menu("View", {entry("view.inspector", "Inspector", "Ctrl+I")})});
    window.setCommandHandler([&shell](const std::string& id) {
        shell.trigger(id);
    });
    window.setWorkspace(&shell.workspace());
    window.resize(1600, 1000);
    window.show();
    //! [workbench_window_usage]

    const auto start = std::chrono::steady_clock::now();
    int shown = 0;
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, [&]() {
        screen->advance(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
        window.view()->update();
        if (frames > 0 && ++shown >= frames) {
            QApplication::quit();
        }
    });
    timer.start(16);
    const int result = QApplication::exec();
    std::printf("Qt window closed after %d frames\n", shown);
    return result;
}

int run_qt_host(Screen which, bool dark, int frames, const std::filesystem::path& data, const std::string& detach)
{
    //! [qt_workbench_host_usage]
    // The workbench in Qt through the toolkit-free host interface; the same run_in_host() runs it in SDL
    WorkbenchHostOptions options;
    options.application = "ex_viz_workbench";
    options.title = "MNE Scan";
    qt::QtWorkbenchHost host(options);
    return run_in_host(host, which, dark, frames, data, detach);
    //! [qt_workbench_host_usage]
}

} // namespace workbench_example
