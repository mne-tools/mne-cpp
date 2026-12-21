//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     window_layout.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of the WindowLayout.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "window_layout.h"
#include "panel_dock.h"
#include "tile_workspace.h"
#include <mne/base/byte_stream.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** @return Whether a layout names every tile of the workspace and no other, in the layout, hidden or detached. */
bool names_every_tile(const TileLayout& layout, const std::vector<std::string>& tiles)
{
    std::set<std::string> named;
    for (const std::string& tile : layout.tiles()) {
        named.insert(tile);
    }
    for (const TileLayout::ParkedTile& parked : layout.hidden()) {
        named.insert(parked.tile);
    }
    for (const TileLayout::ParkedTile& parked : layout.detached()) {
        named.insert(parked.tile);
    }
    return named == std::set<std::string>(tiles.begin(), tiles.end());
}

/** @return Whether a tile is in a window of its own. */
bool is_detached(const TileLayout& layout, const std::string& tile)
{
    return std::ranges::any_of(layout.detached(), [&tile](const TileLayout::ParkedTile& d) { return d.tile == tile; });
}

/** @return Whether a window's screen is connected; a host that cannot tell its screens opens the window where it likes. */
bool on_screen(const WorkbenchHost* host, const WindowPlacement& placement)
{
    if (placement.screen.empty() || host == nullptr) {
        return true;
    }
    const std::vector<std::string> screens = host->screens();
    return screens.empty() || std::ranges::find(screens, placement.screen) != screens.end();
}

/** Closes the window of an undocked tile and docks it now; a tile without a window (no host) is docked in the layout. */
bool dock_now(WorkbenchHost* host, TileWorkspace& workspace, const std::string& tile)
{
    return (host != nullptr && host->dock_tile(tile)) || workspace.redock(tile);
}

/** @return Where a window lies as JSON. */
JSONObject placement_json(const WindowPlacement& window)
{
    return JSONObject{{"screen", window.screen}, {"x", window.x}, {"y", window.y}, {"width", window.width}, {"height", window.height}};
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

WindowLayout::WindowLayout(WorkbenchShell& shell, std::filesystem::path file)
: m_shell(shell)
, m_file(std::move(file))
, m_alive(std::make_shared<bool>(true))
{
    load();
    m_dockState = JSONDocument(m_shell.dock().to_json()).to_json(JSONDocument::Compact);
    if (m_inspectorClosed) {
        m_shell.set_inspector_shown(false);
    }
    m_shell.set_inspector_mode(m_mode);
    TileWorkspace& workspace = m_shell.workspace();
    TileWorkspace::Callbacks callbacks = workspace.callbacks();
    callbacks.layout_changed = [this, chained = callbacks.layout_changed]() {
        if (chained) {
            chained();
        }
        // The layout before the last change, for undoing what the person arranged with the workspace's controls
        m_previous = std::exchange(m_current, m_shell.workspace().layout().to_json());
    };
    callbacks.arranged = [this, chained = callbacks.arranged]() {
        if (chained) {
            chained();
        }
        remember();
        // A tab dragged, a divider moved, a stack merged: undoable; hiding, undocking and docking note themselves
        if (!m_operating) {
            if (const std::optional<TileLayout> before = TileLayout::from_json(m_previous)) {
                note_layout("Arrange views", *before);
            }
        }
    };
    callbacks.arrange_requested = [this](const std::string& command, const std::string& tile) {
        if (command == "arrange.tabs") {
            consolidate(tile);
            return true;
        }
        return handle_command(command);
    };
    callbacks.hide_requested = [this](const std::string& tile) {
        hide(tile);
    };
    callbacks.undock_requested = [this](const std::string& tile) {
        undock(tile);
    };
    callbacks.dock_requested = [this](const std::string& tile) {
        // The request may come from the event handler of the tile's window, which docking destroys: dock afterwards
        if (m_host) {
            m_host->post([this, alive = std::weak_ptr<bool>(m_alive), tile]() {
                if (!alive.expired()) {
                    dock(tile);
                }
            });
        } else {
            dock(tile);
        }
    };
    workspace.set_callbacks(std::move(callbacks));
}

//=============================================================================================================

WindowLayout::~WindowLayout()
{
    set_host(nullptr);
    // The workspace may outlive the layout: it calls nothing of it any more
    TileWorkspace::Callbacks callbacks = m_shell.workspace().callbacks();
    callbacks.arranged = {};
    callbacks.layout_changed = {};
    callbacks.arrange_requested = {};
    callbacks.hide_requested = {};
    callbacks.undock_requested = {};
    callbacks.dock_requested = {};
    m_shell.workspace().set_callbacks(std::move(callbacks));
}

//=============================================================================================================

void WindowLayout::set_steps(std::vector<StepLayout> steps)
{
    m_steps = std::move(steps);
}

//=============================================================================================================

void WindowLayout::set_base(TileLayout layout)
{
    m_base = std::move(layout);
}

//=============================================================================================================

void WindowLayout::set_undo_hook(UndoHook hook)
{
    m_undo = std::move(hook);
}

//=============================================================================================================

const StepLayout* WindowLayout::declaration() const
{
    const auto found = std::ranges::find(m_steps, m_step, &StepLayout::step);
    return found == m_steps.end() ? nullptr : &*found;
}

//=============================================================================================================

TileLayout WindowLayout::declared() const
{
    const TileWorkspace& workspace = m_shell.workspace();
    const std::vector<std::string>& ids = workspace.tile_ids();
    TileLayout layout;
    const StepLayout* own = declaration();
    std::optional<TileLayout> arranged = own != nullptr && !own->arrangement.empty() ? TileLayout::from_json(own->arrangement) : std::nullopt;
    if (arranged) {
        // The step's own arrangement; the tiles it leaves out come at the right, hidden
        layout = std::move(*arranged);
    } else if (m_base) {
        layout = *m_base;
    } else {
        // Without a base, the workspace's tiles where they are, every hidden one shown again
        layout = workspace.layout();
        for (const TileLayout::ParkedTile& hidden : std::vector<TileLayout::ParkedTile>(layout.hidden())) {
            layout.show(hidden.tile);
        }
    }
    // The base names the tiles of the workspace: others go, new ones come at the right
    for (const std::string& tile : layout.tiles()) {
        if (std::ranges::find(ids, tile) == ids.end()) {
            layout.remove_tile(tile);
        }
    }
    for (const std::string& tile : ids) {
        if (!layout.contains(tile) && !layout.is_hidden(tile) && !is_detached(layout, tile)) {
            layout.add_tile(tile, {}, layout.empty() ? DockSide::Center : DockSide::Right);
        }
    }
    if (const StepLayout* step = declaration()) {
        if (!step->tiles.empty()) {
            for (const std::string& tile : layout.tiles()) {
                if (std::ranges::find(step->tiles, tile) == step->tiles.end()) {
                    layout.hide(tile);
                }
            }
        }
        if (!step->active.empty()) {
            layout.activate(step->active);
        }
        if (!step->maximised.empty()) {
            layout.maximise(step->maximised);
        }
    }
    return layout;
}

//=============================================================================================================

void WindowLayout::enter(const std::string& step)
{
    // Where the windows of the step left are, for when it comes back
    if (!m_step.empty() && m_step != step) {
        Memory& left = m_memory[m_step];
        if (keep_windows(left)) {
            save();
        } else if (left == Memory{}) {
            m_memory.erase(m_step);
        }
    }
    m_step = step;
    arrange(true);
}

//=============================================================================================================

void WindowLayout::apply()
{
    arrange(true);
}

//=============================================================================================================

void WindowLayout::arrange(bool carry)
{
    TileWorkspace& workspace = m_shell.workspace();
    const std::vector<std::string> ids = workspace.tile_ids();
    const auto found = m_step.empty() ? m_memory.end() : m_memory.find(m_step);
    const Memory memory = found == m_memory.end() ? Memory{} : found->second;
    m_applying = true;
    if (!ids.empty()) {
        TileLayout layout = declared();
        std::set<std::string> wanted;
        if (memory.layout) {
            if (std::optional<TileLayout> saved = TileLayout::from_json(*memory.layout)) {
                for (const TileLayout::ParkedTile& undocked : saved->detached()) {
                    // A window on a screen that is gone is not opened: the tile stays docked
                    const auto window = memory.windows.find(undocked.tile);
                    if (can_undock() && (window == memory.windows.end() || on_screen(m_host, window->second))) {
                        wanted.insert(undocked.tile);
                    }
                }
                if (names_every_tile(*saved, ids)) {
                    layout = std::move(*saved);
                } else {
                    // The tiles changed since, e.g. a stream came: what the person hid and showed, on the declaration
                    for (const TileLayout::ParkedTile& hidden : saved->hidden()) {
                        layout.hide(hidden.tile);
                    }
                    for (const std::string& tile : saved->tiles()) {
                        layout.show(tile);
                    }
                }
            }
        } else if (carry) {
            // Entering a step keeps the windows of the tiles it shows
            const StepLayout* step = declaration();
            for (const TileLayout::ParkedTile& undocked : workspace.layout().detached()) {
                if (step == nullptr || step->tiles.empty() || std::ranges::find(step->tiles, undocked.tile) != step->tiles.end()) {
                    wanted.insert(undocked.tile);
                }
            }
        }
        // The windows the step does not keep close first
        for (const TileLayout::ParkedTile& undocked : std::vector<TileLayout::ParkedTile>(workspace.layout().detached())) {
            if (!wanted.contains(undocked.tile)) {
                dock_now(m_host, m_shell.workspace(), undocked.tile);
            }
        }
        // Tiles in windows of their own stay there; the others are docked in the layout and undocked below
        std::set<std::string> open;
        for (const TileLayout::ParkedTile& undocked : workspace.layout().detached()) {
            open.insert(undocked.tile);
        }
        for (const TileLayout::ParkedTile& undocked : std::vector<TileLayout::ParkedTile>(layout.detached())) {
            if (!open.contains(undocked.tile)) {
                layout.redock(undocked.tile);
            }
        }
        for (const std::string& tile : open) {
            if (!is_detached(layout, tile)) {
                layout.show(tile);
                layout.detach(tile);
            }
        }
        workspace.set_layout(std::move(layout));
        for (const std::string& tile : wanted) {
            if (!open.contains(tile) && workspace.layout().contains(tile) && workspace.detach(tile)) {
                place(tile);
            }
        }
    }
    m_shell.set_side_collapsed(memory.side_panel.has_value() && !*memory.side_panel);
    m_applying = false;
}

//=============================================================================================================

void WindowLayout::set_host(WorkbenchHost* host, const TextMetrics* metrics)
{
    if (host == m_host) {
        if (host) {
            host->show_detached_tiles(&m_shell.workspace(), metrics);
        }
        return;
    }
    if (m_host) {
        // Where the windows are, for the next start; closing them docks their tiles, which the step does not keep
        if (!m_step.empty()) {
            Memory& memory = m_memory[m_step];
            if (keep_windows(memory)) {
                save();
            } else if (memory == Memory{}) {
                m_memory.erase(m_step);
            }
        }
        m_applying = true;
        m_host->show_detached_tiles(nullptr);
        m_applying = false;
    }
    m_host = host;
    m_shell.workspace().set_undock_available(host != nullptr);
    if (host) {
        host->show_detached_tiles(&m_shell.workspace(), metrics);
        restore_windows();
    }
}

//=============================================================================================================

void WindowLayout::restore_windows()
{
    const auto found = m_step.empty() ? m_memory.end() : m_memory.find(m_step);
    if (found == m_memory.end() || !found->second.layout || !can_undock()) {
        return;
    }
    const std::optional<TileLayout> saved = TileLayout::from_json(*found->second.layout);
    if (!saved) {
        return;
    }
    TileWorkspace& workspace = m_shell.workspace();
    m_applying = true;
    for (const TileLayout::ParkedTile& undocked : saved->detached()) {
        const auto window = found->second.windows.find(undocked.tile);
        // Only on a screen that is still connected; else the tile stays docked
        if ((window == found->second.windows.end() || on_screen(m_host, window->second)) && workspace.layout().contains(undocked.tile) && workspace.detach(undocked.tile)) {
            place(undocked.tile);
        }
    }
    m_applying = false;
}

//=============================================================================================================

bool WindowLayout::can_undock() const noexcept
{
    return m_host != nullptr;
}

//=============================================================================================================

bool WindowLayout::is_undocked(const std::string& tile) const
{
    return is_detached(m_shell.workspace().layout(), tile);
}

//=============================================================================================================

void WindowLayout::place(const std::string& tile)
{
    const int window = m_host ? m_host->detached_tile_window(tile) : 0;
    if (window <= 0) {
        return;
    }
    // Where the step had the window, else another step, else where it was in this session
    std::optional<WindowPlacement> where;
    if (const auto found = m_memory.find(m_step); found != m_memory.end() && found->second.windows.contains(tile)) {
        where = found->second.windows.at(tile);
    }
    for (auto memory = m_memory.begin(); !where && memory != m_memory.end(); ++memory) {
        if (const auto kept = memory->second.windows.find(tile); kept != memory->second.windows.end()) {
            where = kept->second;
        }
    }
    if (!where) {
        where = m_host->tile_window_placement(tile);
    }
    if (where && on_screen(m_host, *where)) {
        static_cast<void>(m_host->place_window(window, *where));
    }
}

//=============================================================================================================

bool WindowLayout::keep_windows(Memory& memory) const
{
    if (m_host == nullptr) {
        return false;
    }
    bool changed = false;
    for (const TileLayout::ParkedTile& undocked : m_shell.workspace().layout().detached()) {
        if (std::optional<WindowPlacement> where = m_host->tile_window_placement(undocked.tile)) {
            auto [it, inserted] = memory.windows.try_emplace(undocked.tile, *where);
            if (!inserted && it->second != *where) {
                it->second = std::move(*where);
                changed = true;
            }
            changed = changed || inserted;
        }
    }
    return changed;
}

//=============================================================================================================

bool WindowLayout::undock(const std::string& tile)
{
    const Operating operating(m_operating);
    TileWorkspace& workspace = m_shell.workspace();
    const WorkbenchTile* shown = workspace.tile(tile);
    if (shown == nullptr || !can_undock() || !workspace.layout().contains(tile)) {
        return false;
    }
    const Memory before = m_memory.contains(m_step) ? m_memory.at(m_step) : Memory{};
    const std::string title = shown->title;
    if (!workspace.detach(tile)) {
        return false;
    }
    if (m_host->detached_tile_window(tile) <= 0) {
        // The host could not open a window: the tile stays docked
        workspace.redock(tile);
        return false;
    }
    place(tile);
    remember();
    note("Undock " + title, m_step, before);
    return true;
}

//=============================================================================================================

bool WindowLayout::dock(const std::string& tile)
{
    const Operating operating(m_operating);
    const WorkbenchTile* undocked = m_shell.workspace().tile(tile);
    if (undocked == nullptr || !is_undocked(tile)) {
        return false;
    }
    if (!m_step.empty()) {
        // Where its window is, for the next time it is undocked and for undoing the docking
        keep_windows(m_memory[m_step]);
    }
    const Memory before = m_memory.contains(m_step) ? m_memory.at(m_step) : Memory{};
    const std::string title = undocked->title;
    dock_now(m_host, m_shell.workspace(), tile);
    remember();
    note("Dock " + title, m_step, before);
    return true;
}

//=============================================================================================================

void WindowLayout::remember()
{
    const TileWorkspace& workspace = m_shell.workspace();
    if (m_applying || m_step.empty() || workspace.tile_ids().empty()) {
        return;
    }
    Memory& memory = m_memory[m_step];
    keep_windows(memory);
    const std::string layout = workspace.layout().to_json();
    // A layout as declared is no change of the person
    if (layout == declared().to_json()) {
        memory.layout.reset();
    } else {
        memory.layout = layout;
    }
    if (memory == Memory{}) {
        m_memory.erase(m_step);
    }
    save();
}

//=============================================================================================================

void WindowLayout::remember_side_panel()
{
    if (m_applying || m_step.empty()) {
        return;
    }
    Memory& memory = m_memory[m_step];
    if (m_shell.side_collapsed()) {
        memory.side_panel = false;
    } else {
        memory.side_panel.reset();
    }
    if (memory == Memory{}) {
        m_memory.erase(m_step);
    }
    save();
}

//=============================================================================================================

void WindowLayout::note(const std::string& label, const std::string& step, const Memory& before)
{
    const auto found = m_memory.find(step);
    const Memory after = found == m_memory.end() ? Memory{} : found->second;
    if (!m_undo || m_applying || m_batch || before == after) {
        return;
    }
    const std::weak_ptr<bool> alive = m_alive;
    const auto restore = [this, alive, step](const Memory& memory) {
        if (alive.expired()) {
            return;
        }
        if (memory == Memory{}) {
            m_memory.erase(step);
        } else {
            m_memory[step] = memory;
        }
        save();
        if (step == m_step) {
            arrange(false);
        }
    };
    m_undo(label, [restore, before]() { restore(before); }, [restore, after]() { restore(after); });
}

//=============================================================================================================

void WindowLayout::note_inspector(InspectorMode before, bool closedBefore)
{
    if (!m_undo || (before == m_mode && closedBefore == m_inspectorClosed)) {
        return;
    }
    const std::weak_ptr<bool> alive = m_alive;
    const auto restore = [this, alive](InspectorMode mode, bool closed) {
        if (alive.expired()) {
            return;
        }
        // Opening first: it may change the mode, which is set after it
        if (closed != m_shell.inspector_closed()) {
            m_shell.set_inspector_shown(!closed);
        }
        m_shell.set_inspector_mode(mode);
        m_mode = mode;
        m_inspectorClosed = closed;
        save();
    };
    std::string label = "Inspector " + std::string(inspector_mode_name(m_mode));
    if (before == m_mode || closedBefore != m_inspectorClosed) {
        label = m_inspectorClosed ? "Close the inspector" : "Open the inspector";
    }
    m_undo(label, [restore, before, closedBefore]() { restore(before, closedBefore); }, [restore, after = m_mode, closed = m_inspectorClosed]() { restore(after, closed); });
}

//=============================================================================================================

void WindowLayout::take_inspector()
{
    const InspectorMode before = m_mode;
    const bool closedBefore = m_inspectorClosed;
    m_mode = m_shell.inspector_mode();
    m_inspectorClosed = m_shell.inspector_closed();
    if (before != m_mode || closedBefore != m_inspectorClosed) {
        save();
        note_inspector(before, closedBefore);
    }
}

//=============================================================================================================

bool WindowLayout::hide(const std::string& tile)
{
    const Operating operating(m_operating);
    const Memory before = m_memory.contains(m_step) ? m_memory.at(m_step) : Memory{};
    const WorkbenchTile* shown = m_shell.workspace().tile(tile);
    if (shown == nullptr || !m_shell.workspace().hide_tile(tile)) {
        return false;
    }
    remember();
    note("Hide " + shown->title, m_step, before);
    return true;
}

//=============================================================================================================

bool WindowLayout::show(const std::string& tile)
{
    const Operating operating(m_operating);
    const Memory before = m_memory.contains(m_step) ? m_memory.at(m_step) : Memory{};
    const WorkbenchTile* hidden = m_shell.workspace().tile(tile);
    if (hidden == nullptr || !m_shell.workspace().show_tile(tile)) {
        return false;
    }
    m_shell.workspace().focus_tile(tile);
    remember();
    note("Show " + hidden->title, m_step, before);
    return true;
}

//=============================================================================================================

void WindowLayout::reset()
{
    const Operating operating(m_operating);
    const Memory before = m_memory.contains(m_step) ? m_memory.at(m_step) : Memory{};
    m_memory.erase(m_step);
    save();
    arrange(false);
    note("Reset the layout", m_step, before);
}

//=============================================================================================================

void WindowLayout::set_inspector_mode(InspectorMode mode)
{
    m_shell.set_inspector_mode(mode);
    take_inspector();
}

//=============================================================================================================

void WindowLayout::set_inspector_shown(bool shown)
{
    m_shell.set_inspector_shown(shown);
    take_inspector();
}

//=============================================================================================================

bool WindowLayout::set_side_panel_shown(bool shown)
{
    if (!m_shell.has_side_panel()) {
        return false;
    }
    const Memory before = m_memory.contains(m_step) ? m_memory.at(m_step) : Memory{};
    m_shell.set_side_collapsed(!shown);
    remember_side_panel();
    note(shown ? "Open the step panel" : "Collapse the step panel", m_step, before);
    return true;
}

//=============================================================================================================

void WindowLayout::note_layout(const std::string& label, const TileLayout& before)
{
    if (!m_undo || m_applying) {
        return;
    }
    const TileLayout after = m_shell.workspace().layout();
    // Maximising and restoring a view is no arrangement to undo
    TileLayout unmaximised = before;
    if (after.maximised().empty()) {
        unmaximised.restore();
    } else {
        unmaximised.maximise(after.maximised());
    }
    if (after.to_json() == before.to_json() || after.to_json() == unmaximised.to_json()) {
        return;
    }
    // Only arrangements of the same tiles: a closed tile is not brought back by undo
    const auto tiles_of = [](const TileLayout& layout) {
        std::vector<std::string> all = layout.tiles();
        for (const TileLayout::ParkedTile& parked : layout.hidden()) {
            all.push_back(parked.tile);
        }
        for (const TileLayout::ParkedTile& parked : layout.detached()) {
            all.push_back(parked.tile);
        }
        std::ranges::sort(all);
        return all;
    };
    if (tiles_of(before) != tiles_of(after)) {
        return;
    }
    const std::weak_ptr<bool> alive = m_alive;
    const auto restore = [this, alive](const TileLayout& layout) {
        if (alive.expired()) {
            return;
        }
        const Operating operating(m_operating);
        m_shell.workspace().set_layout(layout);
        remember();
    };
    m_undo(label, [restore, before]() { restore(before); }, [restore, after]() { restore(after); });
}

//=============================================================================================================

bool WindowLayout::consolidate(const std::string& tile)
{
    TileWorkspace& workspace = m_shell.workspace();
    const std::string into = tile.empty() ? workspace.layout().focused_tile() : tile;
    const TileLayout before = workspace.layout();
    const Operating operating(m_operating);
    if (into.empty() || !workspace.gather_into(into)) {
        return false;
    }
    remember();
    note_layout("Consolidate all to tabs", before);
    return true;
}

//=============================================================================================================

bool WindowLayout::tile_all(TileGrid grid)
{
    TileWorkspace& workspace = m_shell.workspace();
    const TileLayout before = workspace.layout();
    const Operating operating(m_operating);
    if (!workspace.tile_all(grid)) {
        return false;
    }
    remember();
    note_layout(grid == TileGrid::Columns ? "Tile all in columns" : grid == TileGrid::Rows ? "Tile all in rows"
                                                                                           : "Tile all in a grid",
                before);
    return true;
}

//=============================================================================================================

bool WindowLayout::move(const std::string& tile, const std::string& target, DockSide side, int index)
{
    TileWorkspace& workspace = m_shell.workspace();
    const WorkbenchTile* moved = workspace.tile(tile);
    const TileLayout before = workspace.layout();
    const Operating operating(m_operating);
    if (moved == nullptr || !workspace.move_tile(tile, target, side, index)) {
        return false;
    }
    remember();
    note_layout("Move " + moved->title, before);
    return true;
}

//=============================================================================================================

std::vector<std::string> WindowLayout::float_all()
{
    std::vector<std::string> floated;
    if (!can_undock()) {
        return floated;
    }
    {
        const Operating operating(m_operating);
        const bool batch = std::exchange(m_batch, true);
        for (const std::string& tile : m_shell.workspace().layout().tiles()) {
            if (undock(tile)) {
                floated.push_back(tile);
            }
        }
        m_batch = batch;
    }
    if (!floated.empty() && m_undo && !m_applying) {
        const std::weak_ptr<bool> alive = m_alive;
        m_undo(
            "Float all",
            [this, alive, floated]() {
                if (!alive.expired()) {
                    const bool batch = std::exchange(m_batch, true);
                    for (const std::string& tile : floated) {
                        dock(tile);
                    }
                    m_batch = batch;
                }
            },
            [this, alive, floated]() {
                if (!alive.expired()) {
                    const bool batch = std::exchange(m_batch, true);
                    for (const std::string& tile : floated) {
                        undock(tile);
                    }
                    m_batch = batch;
                }
            });
    }
    return floated;
}

//=============================================================================================================

std::vector<std::string> WindowLayout::dock_all()
{
    std::vector<std::string> docked;
    const bool batch = std::exchange(m_batch, true);
    for (const TileLayout::ParkedTile& parked : std::vector<TileLayout::ParkedTile>(m_shell.workspace().layout().detached())) {
        if (dock(parked.tile)) {
            docked.push_back(parked.tile);
        }
    }
    m_batch = batch;
    if (!docked.empty() && m_undo && !m_applying) {
        const std::weak_ptr<bool> alive = m_alive;
        m_undo(
            "Dock all",
            [this, alive, docked]() {
                if (!alive.expired()) {
                    const bool again = std::exchange(m_batch, true);
                    for (const std::string& tile : docked) {
                        undock(tile);
                    }
                    m_batch = again;
                }
            },
            [this, alive, docked]() {
                if (!alive.expired()) {
                    const bool again = std::exchange(m_batch, true);
                    for (const std::string& tile : docked) {
                        dock(tile);
                    }
                    m_batch = again;
                }
            });
    }
    return docked;
}

//=============================================================================================================

bool WindowLayout::handle_command(const std::string& command)
{
    if (command == "arrange.reset") {
        reset();
        return true;
    }
    if (command == "arrange.tabs") {
        consolidate();
        return true;
    }
    if (command == "arrange.columns" || command == "arrange.rows" || command == "arrange.grid") {
        tile_all(command == "arrange.columns" ? TileGrid::Columns : command == "arrange.rows" ? TileGrid::Rows
                                                                                              : TileGrid::Grid);
        return true;
    }
    if (command == "arrange.float_all") {
        float_all();
        return true;
    }
    if (command == "arrange.dock_all") {
        dock_all();
        return true;
    }
    if (command == "arrange.next" || command == "arrange.previous") {
        m_shell.workspace().cycle_focus(command == "arrange.next" ? 1 : -1);
        return true;
    }
    const Memory before = m_memory.contains(m_step) ? m_memory.at(m_step) : Memory{};
    if (command.starts_with("arrange.tile.")) {
        // The shell showed or hid the tile
        const std::string tile = command.substr(13);
        const WorkbenchTile* changed = m_shell.workspace().tile(tile);
        remember();
        if (changed != nullptr) {
            note((m_shell.workspace().is_hidden(tile) ? "Hide " : "Show ") + changed->title, m_step, before);
        }
        return true;
    }
    if (command == "arrange.side_panel" || command == "side.close" || command.starts_with("rail.")) {
        remember_side_panel();
        if (!command.starts_with("rail.")) {
            note(m_shell.side_collapsed() ? "Collapse the step panel" : "Open the step panel", m_step, before);
        }
        return command.starts_with("arrange.");
    }
    if (command == "dock.arranged" || command == "dock.shown") {
        // The dock is the application's, in every step: remembered, and an arrangement undone as the person made it
        const JSONObject after = m_shell.dock().to_json();
        const std::string text = JSONDocument(after).to_json(JSONDocument::Compact);
        if (command == "dock.arranged" && m_undo && !m_dockState.empty() && text != m_dockState) {
            const std::weak_ptr<bool> alive = m_alive;
            const auto restore = [this, alive](const std::string& state) {
                if (alive.expired()) {
                    return;
                }
                m_shell.set_dock_arrangement(JSONDocument::from_json(state).object());
                m_dockState = state;
                save();
            };
            m_undo("Arrange the panels", [restore, before = m_dockState]() { restore(before); }, [restore, text]() { restore(text); });
        }
        m_dockState = text;
        save();
        return true;
    }
    if (command == "arrange.inspector" || command.starts_with("arrange.inspector_mode.") || command == "inspector.close") {
        take_inspector();
        return command.starts_with("arrange.");
    }
    return command.starts_with("arrange.");
}

//=============================================================================================================

void WindowLayout::load()
{
    if (m_file.empty()) {
        return;
    }
    const Expected<std::string> text = read_text_file(m_file);
    if (!text) {
        return;
    }
    JSONParseError error;
    const JSONDocument document = JSONDocument::from_json(*text, &error);
    if (error.error != JSONParseError::NoError || !document.is_object() || document["schema"].to_string() != kSchema) {
        return;
    }
    m_mode = inspector_mode_from_name(document["inspector"].to_string()).value_or(InspectorMode::Automatic);
    m_inspectorClosed = document["inspector_closed"].to_bool(false);
    if (document["dock"].is_object()) {
        m_shell.set_dock_arrangement(document["dock"].to_object());
    }
    for (const auto& member : document["steps"].to_object(JSONObject())) {
        Memory memory;
        if (member.value()["layout"].is_object()) {
            memory.layout = JSONDocument(member.value()["layout"].to_object()).to_json(JSONDocument::Compact);
        }
        if (member.value()["side_panel"].is_bool()) {
            memory.side_panel = member.value()["side_panel"].to_bool();
        }
        for (const auto& window : member.value()["windows"].to_object(JSONObject())) {
            const JSONValue& w = window.value();
            if (w["width"].to_int(0) > 0 && w["height"].to_int(0) > 0) {
                memory.windows[window.key()] = WindowPlacement{w["screen"].to_std_string(), w["x"].to_int(0), w["y"].to_int(0), w["width"].to_int(0), w["height"].to_int(0)};
            }
        }
        if (memory != Memory{}) {
            m_memory[member.key()] = std::move(memory);
        }
    }
}

//=============================================================================================================

void WindowLayout::save() const
{
    if (m_file.empty()) {
        return;
    }
    JSONObject steps;
    for (const auto& [step, memory] : m_memory) {
        JSONObject entry;
        if (memory.layout) {
            entry.insert("layout", JSONDocument::from_json(*memory.layout).object());
        }
        if (memory.side_panel) {
            entry.insert("side_panel", *memory.side_panel);
        }
        if (!memory.windows.empty()) {
            JSONObject windows;
            for (const auto& [tile, window] : memory.windows) {
                windows.insert(tile, placement_json(window));
            }
            entry.insert("windows", std::move(windows));
        }
        steps.insert(step, std::move(entry));
    }
    JSONObject document{{"schema", std::string(kSchema)}, {"inspector", std::string(inspector_mode_name(m_mode))}, {"steps", std::move(steps)}, {"dock", m_shell.dock().to_json()}};
    if (m_inspectorClosed) {
        document.insert("inspector_closed", true);
    }
    std::error_code ignored;
    std::filesystem::create_directories(m_file.parent_path(), ignored);
    // The layout is a convenience: a settings folder that cannot be written loses it, nothing else
    static_cast<void>(write_text_file(m_file, JSONDocument(document).to_json()));
}

//=============================================================================================================

JSONObject WindowLayout::to_json() const
{
    const TileWorkspace& workspace = m_shell.workspace();
    const TileLayout& layout = workspace.layout();
    const StepLayout* step = declaration();
    // The tiles drawn: the shown tab of each stack, or the maximised one
    std::set<std::string> front;
    for (const TileStackSlot& stack : layout.arrange(Rect{0.0, 0.0, 1000.0, 1000.0}, 8.0).stacks) {
        if (!stack.tiles.empty()) {
            front.insert(stack.tiles[static_cast<std::size_t>(stack.active)]);
        }
    }
    JSONArray tiles;
    for (const std::string& id : workspace.tile_ids()) {
        const WorkbenchTile* tile = workspace.tile(id);
        if (tile == nullptr) {
            continue;
        }
        const bool inStep = step == nullptr || step->tiles.empty() || std::ranges::find(step->tiles, id) != step->tiles.end();
        const bool undocked = is_detached(layout, id);
        JSONObject entry{{"id", id},
                         {"title", tile->title},
                         {"visible", layout.contains(id)},
                         {"front", front.contains(id)},
                         {"hidden", layout.is_hidden(id)},
                         {"undocked", undocked},
                         {"focused", layout.focused_tile() == id},
                         {"maximised", layout.maximised() == id},
                         {"in_step", inStep}};
        if (const std::optional<WindowPlacement> window = undocked && m_host ? m_host->tile_window_placement(id) : std::nullopt) {
            entry.insert("window", placement_json(*window));
        }
        tiles.append(std::move(entry));
    }
    const auto found = m_memory.find(m_step);
    const bool changed = found != m_memory.end() && (found->second.layout || found->second.side_panel);
    return JSONObject{{"step", m_step},
                      {"tiles", tiles},
                      {"can_undock", can_undock()},
                      {"side_panel", JSONObject{{"available", m_shell.has_side_panel()}, {"shown", m_shell.side_panel_shown()}, {"title", m_shell.side_panel_title()}}},
                      {"inspector", JSONObject{{"mode", std::string(inspector_mode_name(m_shell.inspector_mode()))}, {"shown", m_shell.inspector_shown()}, {"closed", m_shell.inspector_closed()}, {"unseen", m_shell.inspector_has_unseen_content()}, {"title", m_shell.inspector_title()}}},
                      {"changed", changed},
                      {"layout", JSONDocument::from_json(layout.to_json()).object()}};
}

//=============================================================================================================

void WindowLayout::add_tile_menu(std::vector<MenuItemDescription>& menus) const
{
    const auto view = std::ranges::find(menus, std::string("View"), &MenuItemDescription::label);
    if (view == menus.end()) {
        return;
    }
    const TileWorkspace& workspace = m_shell.workspace();
    const StepLayout* step = declaration();
    MenuItemDescription tiles;
    tiles.label = "Tiles";
    // The last tile shown stays: the workspace hides no tile when it is the only one
    const auto shown = std::ranges::count_if(workspace.tile_ids(), [&workspace](const std::string& id) { return !workspace.is_hidden(id); });
    for (const bool inStep : {true, false}) {
        for (const std::string& id : workspace.tile_ids()) {
            const WorkbenchTile* tile = workspace.tile(id);
            const bool declared = step == nullptr || step->tiles.empty() || std::ranges::find(step->tiles, id) != step->tiles.end();
            if (tile == nullptr || declared != inStep || (!declared && workspace.is_hidden(id))) {
                continue;
            }
            MenuItemDescription entry;
            entry.id = "arrange.tile." + id;
            entry.label = tile->title;
            entry.icon = tile->icon;
            entry.checkable = true;
            entry.checked = !workspace.is_hidden(id);
            // An undocked tile is in its window; its Dock button brings it back
            entry.enabled = !is_detached(workspace.layout(), id) && !(entry.checked && shown <= 1);
            tiles.children.push_back(std::move(entry));
        }
    }
    if (tiles.children.empty()) {
        return;
    }
    std::erase_if(view->children, [](const MenuItemDescription& item) { return item.label == "Tiles" && !item.children.empty(); });
    MenuItemDescription separator;
    separator.separator = true;
    view->children.insert(view->children.begin(), {std::move(tiles), std::move(separator)});
}

//=============================================================================================================

std::size_t WindowLayout::tile_menu_state() const
{
    std::vector<MenuItemDescription> menus(1);
    menus.front().label = "View";
    add_tile_menu(menus);
    std::size_t state = std::hash<std::string>{}(m_step);
    for (const MenuItemDescription& item : menus.front().children.empty() ? std::vector<MenuItemDescription>() : menus.front().children.front().children) {
        state = state * 31U + std::hash<std::string>{}(item.id) + (item.checked ? 1U : 0U) + (item.enabled ? 2U : 0U);
    }
    return state;
}

//=============================================================================================================

WorkbenchShell& WindowLayout::shell() noexcept
{
    return m_shell;
}

//=============================================================================================================

const std::filesystem::path& WindowLayout::file() const noexcept
{
    return m_file;
}

//=============================================================================================================

bool WindowLayout::has_base() const noexcept
{
    return m_base.has_value();
}

//=============================================================================================================

const std::optional<TileLayout>& WindowLayout::base() const noexcept
{
    return m_base;
}

//=============================================================================================================

const std::string& WindowLayout::step() const noexcept
{
    return m_step;
}
