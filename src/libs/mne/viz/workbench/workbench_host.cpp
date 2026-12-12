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
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** Keeps where the window of a tile lies, for when it is undocked again. */
void keep_placement(const WorkbenchHost& host, std::map<std::string, WindowPlacement>& placements, const std::string& tile, int id)
{
    if (std::optional<WindowPlacement> placement = host.window_placement(id)) {
        placements[tile] = std::move(*placement);
    }
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

bool mne::viz::runs_in_macos_bundle()
{
#if defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> path(size + 1, '\0');
    if (_NSGetExecutablePath(path.data(), &size) != 0) {
        return false;
    }
    return std::string(path.data()).find(".app/Contents/MacOS/") != std::string::npos;
#else
    return false;
#endif
}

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

void WorkbenchHost::set_drop_handler(std::function<void(const std::vector<std::filesystem::path>& files)> handler)
{
    m_dropHandler = std::move(handler);
}

//=============================================================================================================

bool WorkbenchHost::accepts_drops() const noexcept
{
    return static_cast<bool>(m_dropHandler);
}

//=============================================================================================================

void WorkbenchHost::files_dropped(const std::vector<std::filesystem::path>& files)
{
    if (m_dropHandler && !files.empty()) {
        m_dropHandler(files);
    }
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
            keep_placement(*this, m_tilePlacements, tile, id);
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
            keep_placement(*this, m_tilePlacements, tile, id);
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

std::vector<std::string> WorkbenchHost::screens() const
{
    return {};
}

//=============================================================================================================

std::optional<WindowPlacement> WorkbenchHost::window_placement(int /*id*/) const
{
    return std::nullopt;
}

//=============================================================================================================

bool WorkbenchHost::place_window(int /*id*/, const WindowPlacement& /*placement*/)
{
    return false;
}

//=============================================================================================================

std::optional<WindowPlacement> WorkbenchHost::tile_window_placement(const std::string& tile) const
{
    if (const int id = detached_tile_window(tile); id > 0) {
        if (std::optional<WindowPlacement> placement = window_placement(id)) {
            return placement;
        }
    }
    const auto it = m_tilePlacements.find(tile);
    return it == m_tilePlacements.end() ? std::nullopt : std::optional<WindowPlacement>(it->second);
}

//=============================================================================================================

bool WorkbenchHost::dock_tile(const std::string& tile)
{
    const auto it = m_tileWindows.find(tile);
    if (it == m_tileWindows.end()) {
        return false;
    }
    const int id = it->second;
    keep_placement(*this, m_tilePlacements, tile, id);
    m_tileWindows.erase(it);
    close_window(id);
    if (m_workspace) {
        m_workspace->redock(tile);
    }
    return true;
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
            keep_placement(*this, m_tilePlacements, tile, id);
            m_tileWindows.erase(it);
            if (m_workspace && m_workspace->callbacks().dock_requested) {
                // The owner of the layout docks it, e.g. to remember and undo it
                m_workspace->callbacks().dock_requested(tile);
            } else if (m_workspace) {
                m_workspace->redock(tile);
            }
            return;
        }
    }
    if (m_windowClosedHandler) {
        m_windowClosedHandler(id);
    }
}
