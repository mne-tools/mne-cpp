//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     workbench_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of WorkbenchWindow.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "workbench_window.h"

#include "render_surface_view.h"
#include <mne/viz/workbench/tile_workspace.h>
#if defined(__APPLE__)
#include <crt_externs.h>
#endif

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEvent>
#include <QFileOpenEvent>
#include <QFileDialog>
#include <QKeySequence>
#include <QMenu>
#include <QMenuBar>
#include <QMimeData>
#include <QScreen>
#include <QUrl>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <filesystem>
#include <format>
#include <span>
#include <system_error>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz::qt;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

WorkbenchWindow::WorkbenchWindow(QWidget* parent)
: QMainWindow(parent)
, m_view(new RenderSurfaceView(this))
{
    setCentralWidget(m_view);
    m_view->setFocusPolicy(Qt::StrongFocus);
    resize(1600, 1000);
}

//=============================================================================================================

WorkbenchWindow::~WorkbenchWindow()
{
    setWorkspace(nullptr);
    while (!m_windows.empty()) {
        closeWindow(m_windows.begin()->first);
    }
    m_view->setClient(nullptr);
}

//=============================================================================================================

void WorkbenchWindow::setClient(viz::RenderSurfaceClient* client)
{
    m_view->setClient(client);
    m_view->setFocus();
}

//=============================================================================================================

RenderSurfaceView* WorkbenchWindow::view() const
{
    return m_view;
}

//=============================================================================================================

void WorkbenchWindow::setMenus(const std::vector<viz::MenuItemDescription>& menus)
{
    menuBar()->clear();
    m_actions.clear();
    for (const viz::MenuItemDescription& menu : menus) {
        if (menu.separator) {
            continue;
        }
        if (menu.children.empty()) {
            menuBar()->addAction(makeAction(menu, menuBar()));
            continue;
        }
        QMenu* sub = menuBar()->addMenu(QString::fromStdString(menu.label));
        sub->setEnabled(menu.enabled);
        addEntries(sub, menu.children);
    }
}

//=============================================================================================================

void WorkbenchWindow::setCommandHandler(std::function<void(const std::string& id)> handler)
{
    m_handler = std::move(handler);
}

//=============================================================================================================

QAction* WorkbenchWindow::menuAction(const std::string& id) const
{
    const auto it = m_actions.find(id);
    return it == m_actions.end() ? nullptr : it->second;
}

//=============================================================================================================

void WorkbenchWindow::setWorkspace(viz::TileWorkspace* workspace)
{
    if (workspace == m_workspace) {
        return;
    }
    if (m_workspace) {
        while (!m_detached.empty()) {
            const std::string tile = m_detached.begin()->first;
            closeDetachedTile(tile);
            m_workspace->redock(tile);
        }
        viz::TileWorkspace::Callbacks callbacks = m_workspace->callbacks();
        callbacks.detach_requested = std::move(m_previousDetach);
        callbacks.redock_requested = std::move(m_previousRedock);
        m_workspace->set_callbacks(std::move(callbacks));
    }
    m_workspace = workspace;
    m_previousDetach = nullptr;
    m_previousRedock = nullptr;
    if (!workspace) {
        return;
    }
    viz::TileWorkspace::Callbacks callbacks = workspace->callbacks();
    m_previousDetach = callbacks.detach_requested;
    m_previousRedock = callbacks.redock_requested;
    callbacks.detach_requested = [this](const std::string& tile) {
        showDetachedTile(tile);
        if (m_previousDetach) {
            m_previousDetach(tile);
        }
    };
    callbacks.redock_requested = [this](const std::string& tile) {
        // The request comes from the detached view's own event handler, which docking destroys: dock afterwards
        closeDetachedTile(tile);
        if (m_previousRedock) {
            m_previousRedock(tile);
        }
        QMetaObject::invokeMethod(
            this,
            [this, tile]() {
                if (m_workspace) {
                    m_workspace->redock(tile);
                }
            },
            Qt::QueuedConnection);
    };
    workspace->set_callbacks(std::move(callbacks));
}

//=============================================================================================================

int WorkbenchWindow::detachedTileCount() const
{
    return static_cast<int>(m_detached.size());
}

//=============================================================================================================

RenderSurfaceView* WorkbenchWindow::detachedTileView(const std::string& tile) const
{
    const auto it = m_detached.find(tile);
    return it == m_detached.end() ? nullptr : windowView(it->second);
}

//=============================================================================================================

RenderSurfaceView* WorkbenchWindow::windowView(int id) const
{
    const auto it = m_windows.find(id);
    return it == m_windows.end() ? nullptr : it->second;
}

//=============================================================================================================

int WorkbenchWindow::openWindow(viz::RenderSurfaceClient& client, const std::string& title, int width, int height)
{
    auto* view = new RenderSurfaceView(this);
    view->setWindowFlag(Qt::Window);
    view->setApi(m_view->api());
    view->setWindowTitle(QString::fromStdString(title));
    view->resize(width, height);
    view->setClient(&client);
    view->installEventFilter(this);
    const int id = m_nextWindow++;
    m_windows[id] = view;
    view->show();
    return id;
}

//=============================================================================================================

void WorkbenchWindow::closeWindow(int id)
{
    const auto it = m_windows.find(id);
    if (it == m_windows.end()) {
        return;
    }
    if (std::optional<viz::WindowPlacement> placement = windowPlacement(id)) {
        m_closedPlacements[id] = std::move(*placement);
    }
    RenderSurfaceView* view = it->second;
    m_windows.erase(it);
    view->removeEventFilter(this);
    view->setClient(nullptr);
    view->hide();
    view->deleteLater();
}

//=============================================================================================================

std::vector<std::string> WorkbenchWindow::screens() const
{
    // The screens of the desktop the main window is on, in their order
    std::vector<std::string> names;
    const auto* own = m_view->screen();
    if (own == nullptr) {
        return names;
    }
    for (const auto* screen : own->virtualSiblings()) {
        // Two monitors of the same model have the same name: the second is told apart by its number
        std::string name = screen->name().isEmpty() ? std::format("Screen {}", names.size() + 1) : screen->name().toStdString();
        const auto same = std::ranges::count_if(names, [&name](const std::string& n) { return n == name || n.starts_with(name + " ("); });
        if (same > 0) {
            name += std::format(" ({})", same + 1);
        }
        names.push_back(std::move(name));
    }
    return names;
}

//=============================================================================================================

std::optional<mne::viz::WindowPlacement> WorkbenchWindow::windowPlacement(int id) const
{
    const RenderSurfaceView* view = windowView(id);
    if (!view) {
        const auto closed = m_closedPlacements.find(id);
        return closed == m_closedPlacements.end() ? std::nullopt : std::optional<viz::WindowPlacement>(closed->second);
    }
    const auto geometry = view->geometry();
    const auto* own = view->screen();
    const auto* main = m_view->screen();
    if (own != nullptr && main != nullptr) {
        const auto index = main->virtualSiblings().indexOf(own);
        const std::vector<std::string> names = screens();
        if (index >= 0 && static_cast<std::size_t>(index) < names.size()) {
            const auto area = own->geometry();
            return viz::WindowPlacement{names[static_cast<std::size_t>(index)], geometry.x() - area.x(), geometry.y() - area.y(), geometry.width(), geometry.height()};
        }
    }
    return viz::WindowPlacement{std::string(), geometry.x(), geometry.y(), geometry.width(), geometry.height()};
}

//=============================================================================================================

bool WorkbenchWindow::placeWindow(int id, const mne::viz::WindowPlacement& placement)
{
    RenderSurfaceView* view = windowView(id);
    const std::vector<std::string> names = screens();
    const auto found = std::ranges::find(names, placement.screen);
    if (!view || m_view->screen() == nullptr || found == names.end() || placement.width <= 0 || placement.height <= 0) {
        return false;
    }
    const auto all = m_view->screen()->virtualSiblings();
    const auto index = found - names.begin();
    if (index >= static_cast<std::ptrdiff_t>(all.size())) {
        return false;
    }
    // Inside the screen's available area, so a window of a larger screen that is now smaller stays reachable
    const auto* screen = all[index];
    const auto whole = screen->geometry();
    const auto area = screen->availableGeometry();
    const int width = std::min(placement.width, area.width());
    const int height = std::min(placement.height, area.height());
    const int x = std::clamp(whole.x() + placement.x, area.left(), area.left() + area.width() - width);
    const int y = std::clamp(whole.y() + placement.y, area.top(), area.top() + area.height() - height);
    view->setGeometry(x, y, width, height);
    return true;
}

//=============================================================================================================

void WorkbenchWindow::setWindowClosedHandler(std::function<void(int id)> handler)
{
    m_windowClosed = std::move(handler);
}

//=============================================================================================================

void WorkbenchWindow::setCloseHandler(std::function<bool()> handler)
{
    m_closeHandler = std::move(handler);
}

//=============================================================================================================

void WorkbenchWindow::setDropHandler(std::function<void(const std::vector<std::filesystem::path>& files)> handler, std::function<bool()> accepts)
{
    m_dropHandler = std::move(handler);
    m_acceptsDrops = std::move(accepts);
    setAcceptDrops(static_cast<bool>(m_dropHandler));
    // The desktop hands files opened with the application (a double click in Finder) to the application object
    qApp->installEventFilter(this);
}

//=============================================================================================================

void WorkbenchWindow::dragEnterEvent(QDragEnterEvent* event)
{
    const bool local = event->mimeData()->hasUrls() && std::ranges::any_of(event->mimeData()->urls(), [](const auto& url) { return url.isLocalFile(); });
    if (m_dropHandler && (!m_acceptsDrops || m_acceptsDrops()) && local) {
        event->acceptProposedAction();
    }
}

//=============================================================================================================

void WorkbenchWindow::dropEvent(QDropEvent* event)
{
    std::vector<std::filesystem::path> files;
    for (const auto& url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            files.emplace_back(url.toLocalFile().toStdU16String());
        }
    }
    if (m_dropHandler && !files.empty()) {
        event->acceptProposedAction();
        m_dropHandler(files);
    }
}

//=============================================================================================================

void WorkbenchWindow::closeEvent(QCloseEvent* event)
{
    if (m_closeHandler && !m_closeHandler()) {
        event->ignore();
        return;
    }
    QMainWindow::closeEvent(event);
}

//=============================================================================================================

std::optional<std::string> WorkbenchWindow::openFile(const std::string& title, const std::string& filter, const std::string& directory)
{
    const QString path = QFileDialog::getOpenFileName(this, QString::fromStdString(title), QString::fromStdString(directory), QString::fromStdString(filter));
    return path.isEmpty() ? std::nullopt : std::optional<std::string>(path.toStdString());
}

//=============================================================================================================

std::optional<std::string> WorkbenchWindow::saveFile(const std::string& title, const std::string& filter, const std::string& path)
{
    const QString chosen = QFileDialog::getSaveFileName(this, QString::fromStdString(title), QString::fromStdString(path), QString::fromStdString(filter));
    return chosen.isEmpty() ? std::nullopt : std::optional<std::string>(chosen.toStdString());
}

//=============================================================================================================

bool WorkbenchWindow::eventFilter(QObject* watched, QEvent* event)
{
    // A file opened with the application by the desktop arrives as a dropped one. macOS also hands every argument of
    // the command line that does not begin with '-' over as a file to open (also an option's value such as the 1440x900
    // of --size), which the application has read from its command line already: those are not opened again
    if (event->type() == QEvent::FileOpen && m_dropHandler) {
        const std::filesystem::path file(static_cast<QFileOpenEvent*>(event)->file().toStdU16String());
        bool given = false;
#if defined(__APPLE__)
        const auto absolute = [](const std::filesystem::path& path) {
            std::error_code error;
            return std::filesystem::absolute(path, error).lexically_normal();
        };
        const std::span<char*> arguments(*_NSGetArgv(), static_cast<std::size_t>(*_NSGetArgc()));
        for (const char* argument : arguments.subspan(1)) {
            given = given || absolute(std::filesystem::path(argument)) == absolute(file);
        }
#endif
        if (!given) {
            m_dropHandler({file});
        }
        return true;
    }
    if (event->type() == QEvent::Close) {
        for (const auto& [id, view] : m_windows) {
            if (view != watched) {
                continue;
            }
            const int window = id;
            for (const auto& [tile, tileWindow] : m_detached) {
                if (tileWindow == window) {
                    const std::string name = tile;
                    closeDetachedTile(name);
                    if (m_workspace) {
                        m_workspace->redock(name);
                    }
                    return QMainWindow::eventFilter(watched, event);
                }
            }
            closeWindow(window);
            if (m_windowClosed) {
                m_windowClosed(window);
            }
            break;
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

//=============================================================================================================

void WorkbenchWindow::addEntries(QMenu* menu, const std::vector<viz::MenuItemDescription>& entries)
{
    for (const viz::MenuItemDescription& entry : entries) {
        if (entry.separator) {
            menu->addSeparator();
        } else if (!entry.children.empty()) {
            QMenu* sub = menu->addMenu(QString::fromStdString(entry.label));
            sub->setEnabled(entry.enabled);
            addEntries(sub, entry.children);
        } else {
            menu->addAction(makeAction(entry, menu));
        }
    }
}

//=============================================================================================================

QAction* WorkbenchWindow::makeAction(const viz::MenuItemDescription& entry, QObject* parent)
{
    auto* action = new QAction(QString::fromStdString(entry.label), parent);
    action->setEnabled(entry.enabled);
    action->setCheckable(entry.checkable);
    action->setChecked(entry.checked);
    if (!entry.shortcut.empty()) {
        // Portable text maps Ctrl to Cmd on macOS
        action->setShortcut(QKeySequence::fromString(QString::fromStdString(entry.shortcut), QKeySequence::PortableText));
        action->setShortcutContext(Qt::ApplicationShortcut);
    }
    const std::string id = entry.id;
    connect(action, &QAction::triggered, this, [this, id]() {
        if (m_handler) {
            m_handler(id);
        }
    });
    if (!id.empty()) {
        m_actions[id] = action;
    }
    return action;
}

//=============================================================================================================

void WorkbenchWindow::showDetachedTile(const std::string& tile)
{
    viz::RenderSurfaceClient* client = m_workspace ? m_workspace->detached_view(tile) : nullptr;
    if (!client || m_detached.contains(tile)) {
        return;
    }
    const viz::WorkbenchTile* description = m_workspace->tile(tile);
    m_detached[tile] = openWindow(*client, description ? description->title : tile, 900, 600);
}

//=============================================================================================================

void WorkbenchWindow::closeDetachedTile(const std::string& tile)
{
    const auto it = m_detached.find(tile);
    if (it == m_detached.end()) {
        return;
    }
    const int id = it->second;
    m_detached.erase(it);
    closeWindow(id);
}
