//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     workbench_host.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of WorkbenchHost.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "workbench_host.h"
#include "tile_workspace.h"
#include <mne/viz/host/render_surface.h>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

WorkbenchHost::WorkbenchHost() = default;

//=============================================================================================================

WorkbenchHost::~WorkbenchHost() = default;

//=============================================================================================================

void WorkbenchHost::set_command_handler(std::function<void(const std::string& id)> handler)
{
    m_commandHandler = std::move(handler);
}

//=============================================================================================================

void WorkbenchHost::set_close_handler(std::function<bool()> handler)
{
    m_closeHandler = std::move(handler);
}

//=============================================================================================================

void WorkbenchHost::set_window_closed_handler(std::function<void(int id)> handler)
{
    m_windowClosedHandler = std::move(handler);
}

//=============================================================================================================

void WorkbenchHost::show_detached_tiles(TileWorkspace* workspace, const TextMetrics* metrics)
{
    m_tileMetrics = metrics;
    if (workspace == m_workspace) {
        return;
    }
    if (m_workspace) {
        while (!m_tileWindows.empty()) {
            const auto [tile, id] = *m_tileWindows.begin();
            m_tileWindows.erase(m_tileWindows.begin());
            close_window(id);
            m_workspace->redock(tile);
        }
        TileWorkspace::Callbacks callbacks = m_workspace->callbacks();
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
    TileWorkspace::Callbacks callbacks = workspace->callbacks();
    m_previousDetach = callbacks.detach_requested;
    m_previousRedock = callbacks.redock_requested;
    callbacks.detach_requested = [this](const std::string& tile) {
        RenderSurfaceClient* view = m_workspace->detached_view(tile);
        if (view && !m_tileWindows.contains(tile)) {
            if (m_tileMetrics) {
                view->set_text_metrics(m_tileMetrics);
            }
            const WorkbenchTile* description = m_workspace->tile(tile);
            const int id = open_window(*view, description ? description->title : tile, 900, 600);
            if (id > 0) {
                m_tileWindows[tile] = id;
            } else {
                // No window: the tile goes back into the workspace
                post([this, tile]() {
                    if (m_workspace) {
                        m_workspace->redock(tile);
                    }
                });
            }
        }
        if (m_previousDetach) {
            m_previousDetach(tile);
        }
    };
    callbacks.redock_requested = [this](const std::string& tile) {
        if (const auto it = m_tileWindows.find(tile); it != m_tileWindows.end()) {
            const int id = it->second;
            m_tileWindows.erase(it);
            close_window(id);
        }
        if (m_previousRedock) {
            m_previousRedock(tile);
        }
        // The request comes from the detached view's own event handler, which docking destroys: dock afterwards
        post([this, tile]() {
            if (m_workspace) {
                m_workspace->redock(tile);
            }
        });
    };
    workspace->set_callbacks(std::move(callbacks));
}

//=============================================================================================================

int WorkbenchHost::detached_tile_window(const std::string& tile) const
{
    const auto it = m_tileWindows.find(tile);
    return it == m_tileWindows.end() ? 0 : it->second;
}

//=============================================================================================================

void WorkbenchHost::run_command(const std::string& id)
{
    if (m_commandHandler) {
        m_commandHandler(id);
    }
}

//=============================================================================================================

bool WorkbenchHost::may_close()
{
    return !m_closeHandler || m_closeHandler();
}

//=============================================================================================================

void WorkbenchHost::window_closed(int id)
{
    for (auto it = m_tileWindows.begin(); it != m_tileWindows.end(); ++it) {
        if (it->second == id) {
            const std::string tile = it->first;
            m_tileWindows.erase(it);
            if (m_workspace) {
                m_workspace->redock(tile);
            }
            return;
        }
    }
    if (m_windowClosedHandler) {
        m_windowClosedHandler(id);
    }
}
