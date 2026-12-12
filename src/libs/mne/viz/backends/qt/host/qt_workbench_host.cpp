//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     qt_workbench_host.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of QtWorkbenchHost.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "qt_workbench_host.h"
#include "render_surface_view.h"
#include "workbench_window.h"
#include "sceneinput.h"

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>
#include <QIcon>
#include <QTimer>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <filesystem>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne::viz::qt;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

struct QtWorkbenchHost::Private
{
    std::string name;
    int argc = 1;
    std::array<char*, 2> argv{};
    std::unique_ptr<QApplication> application; // only if none existed; made before the window
    std::unique_ptr<WorkbenchWindow> window;
    std::string error;
    bool running = false;
    bool closing = false;
};

//=============================================================================================================

QtWorkbenchHost::QtWorkbenchHost(const WorkbenchHostOptions& options)
: m_impl(std::make_unique<Private>())
{
    m_impl->name = options.application;
    if (QApplication::instance() == nullptr) {
        m_impl->argv[0] = m_impl->name.data();
        m_impl->application = std::make_unique<QApplication>(m_impl->argc, m_impl->argv.data());
    }
    QApplication::setApplicationName(QString::fromStdString(options.application));
    if (!options.icon.empty() && !runs_in_macos_bundle()) {
        QApplication::setWindowIcon(QIcon(QString::fromStdString(options.icon.string())));
    }

    m_impl->window = std::make_unique<WorkbenchWindow>();
    WorkbenchWindow& window = *m_impl->window;
    window.setWindowTitle(QString::fromStdString(options.title));
    window.resize(options.width, options.height);
    window.setCommandHandler([this](const std::string& id) {
        run_command(id);
    });
    window.setWindowClosedHandler([this](int id) {
        window_closed(id);
    });
    window.setDropHandler([this](const std::vector<std::filesystem::path>& files) { files_dropped(files); }, [this]() { return accepts_drops(); });
    window.setCloseHandler([this]() {
        if (!m_impl->closing && !may_close()) {
            return false;
        }
        // Detached tiles have windows of their own: the application ends with its main window
        if (m_impl->running) {
            QMetaObject::invokeMethod(QCoreApplication::instance(), &QCoreApplication::quit, Qt::QueuedConnection);
        }
        return true;
    });
}

//=============================================================================================================

QtWorkbenchHost::~QtWorkbenchHost()
{
    m_impl->window.reset();
    m_impl->application.reset();
}

//=============================================================================================================

WorkbenchWindow& QtWorkbenchHost::window()
{
    return *m_impl->window;
}

//=============================================================================================================

bool QtWorkbenchHost::is_open() const
{
    return true;
}

//=============================================================================================================

const std::string& QtWorkbenchHost::error() const
{
    return m_impl->error;
}

//=============================================================================================================

std::string QtWorkbenchHost::renderer_name() const
{
    return m_impl->window->view()->rendererName();
}

//=============================================================================================================

bool QtWorkbenchHost::native_menus() const
{
    return true;
}

//=============================================================================================================

void QtWorkbenchHost::set_menus(const std::vector<MenuItemDescription>& menus)
{
    m_impl->window->setMenus(menus);
}

//=============================================================================================================

int QtWorkbenchHost::run(RenderSurfaceClient& root, const std::function<void(std::int64_t now_ms)>& tick)
{
    WorkbenchWindow& window = *m_impl->window;
    if (m_impl->closing) {
        m_impl->closing = false;
        return 0;
    }
    const std::int64_t first = frame_count();
    window.setClient(&root);
    window.show();

    // The application advances with the host's frame clock; views ask for frames themselves
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &window, [&tick]() {
        if (tick) {
            tick(scene_timestamp_ms());
        }
    });
    timer.start(16);
    m_impl->running = true;
    QApplication::exec();
    m_impl->running = false;
    m_impl->closing = false;
    timer.stop();

    window.hide();
    window.setClient(nullptr);
    return static_cast<int>(frame_count() - first);
}

//=============================================================================================================

void QtWorkbenchHost::close()
{
    m_impl->closing = true;
    if (m_impl->running) {
        m_impl->window->close();
    }
}

//=============================================================================================================

int QtWorkbenchHost::open_window(RenderSurfaceClient& client, const std::string& title, int width, int height)
{
    return m_impl->window->openWindow(client, title, width, height);
}

//=============================================================================================================

void QtWorkbenchHost::close_window(int id)
{
    m_impl->window->closeWindow(id);
}

//=============================================================================================================

std::vector<std::string> QtWorkbenchHost::screens() const
{
    return m_impl->window->screens();
}

//=============================================================================================================

std::optional<WindowPlacement> QtWorkbenchHost::window_placement(int id) const
{
    return m_impl->window->windowPlacement(id);
}

//=============================================================================================================

bool QtWorkbenchHost::place_window(int id, const WindowPlacement& placement)
{
    return m_impl->window->placeWindow(id, placement);
}

//=============================================================================================================

void QtWorkbenchHost::post(std::function<void()> task)
{
    QMetaObject::invokeMethod(
        m_impl->window.get(),
        [task = std::move(task)]() {
            task();
        },
        Qt::QueuedConnection);
}

//=============================================================================================================

double QtWorkbenchHost::last_frame_ms() const
{
    return m_impl->window->view()->lastFrameMs();
}

//=============================================================================================================

std::int64_t QtWorkbenchHost::frame_count() const
{
    return m_impl->window->view()->frameCount();
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::unique_ptr<WorkbenchHost> mne::viz::qt::make_workbench_host(const WorkbenchHostOptions& options)
{
    return std::make_unique<QtWorkbenchHost>(options);
}
