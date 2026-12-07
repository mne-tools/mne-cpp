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

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QAction>
#include <QCloseEvent>
#include <QEvent>
#include <QFileDialog>
#include <QKeySequence>
#include <QMenu>
#include <QMenuBar>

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
    RenderSurfaceView* view = it->second;
    m_windows.erase(it);
    view->removeEventFilter(this);
    view->setClient(nullptr);
    view->hide();
    view->deleteLater();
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
