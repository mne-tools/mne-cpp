//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     window_layout.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    WindowLayout: the tiles each workflow step shows, the changes a person made to them per step, the side
 *           panel and the inspector mode of a WorkbenchShell, kept in the person's settings (D57).
 */

#ifndef VIZ_WINDOW_LAYOUT_H
#define VIZ_WINDOW_LAYOUT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "tile_layout.h"
#include "workbench_host.h"
#include "workbench_shell.h"
#include <mne/base/json.h>
#include <mne/viz/viz_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

class TextMetrics;

//=============================================================================================================
/**
 * @brief What a workflow step shows: the tiles it needs, the one brought forward and a maximised one.
 *
 * @snippet ex_viz_application/main.cpp window_layout_usage
 *
 * @since 3.0.0
 */
struct StepLayout
{
    std::string step;               /**< The step, e.g. "labels"; as the stepper reports it ("step.<id>"). */
    std::vector<std::string> tiles; /**< The tiles it shows; the others are hidden. Empty for every tile. */
    std::string active;             /**< The tile brought forward and given the focus; empty to keep the base layout's. */
    std::string maximised;          /**< A tile shown alone; empty for none. */
    std::string arrangement;        /**< Where the step's tiles go as TileLayout JSON, e.g. other weights; empty for the base layout. */
};

//=============================================================================================================
/**
 * @brief The window management of a WorkbenchShell (D57): every workflow step shows only the tiles it needs, and
 * what a person changes - tiles hidden, shown, moved or resized, the side panel collapsed - is remembered per step
 * and kept with the inspector mode in a JSON file of the person's settings, e.g.
 * user_settings_dir()/mne_analyze/layout.json:
 *
 * @code
 * {"schema": "mne-cpp.window-layout/1", "inspector": "automatic", "inspector_closed": true,
 *  "steps": {"labels": {"layout": {"version": 1, "root": ..., "hidden": [...], "detached": [...]}, "side_panel": false,
 *                       "windows": {"brain": {"screen": "DELL U2720Q", "x": 40, "y": 30, "width": 900, "height": 600}}}}}
 * @endcode
 *
 * A tile the person undocks (undock(), the Undock button of its header) is shown in a window of the host
 * (set_host()) that can go to any screen; the step remembers it undocked with the screen, position and size of its
 * window and opens the window there again - on start only on a screen that is still connected, else the tile stays
 * docked. Closing the window docks the tile where it was (dock()). Entering a step keeps the windows of the tiles it
 * shows unless the step remembers otherwise.
 *
 * The application gives the base layout of every tile (set_base()), declares its steps (set_steps()) and enters
 * a step whenever it changes (enter()); a step without a declaration shows every tile. reset() forgets the person's
 * changes of the current step. The side panel is kept collapsed or open per step; the inspector closed by the person
 * ("inspector_closed", WorkbenchShell::inspector_closed()) and its mode for the whole application. The shell's layout
 * popover, its panel toggles and the hide, undock and dock buttons of the tiles end here through handle_command() and
 * the workspace's callbacks; hide(), show(), undock(), dock(), reset(), set_inspector_mode(), set_inspector_shown()
 * and set_side_panel_shown() are what the ui.tiles.*, ui.layout.reset, ui.inspector.mode, ui.inspector.toggle and
 * ui.sidebar.toggle commands run. Each of them, also from the popover, is handed to the undo hook with how to take it back.
 *
 * @snippet ex_viz_application/main.cpp window_layout_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT WindowLayout
{
public:
    /** Receives an undoable change: its label, how to take it back and how to make it again. */
    using UndoHook = std::function<void(const std::string& label, std::function<void()> undo, std::function<void()> redo)>;

    /** The schema of the settings file. @since 3.0.0 */
    static constexpr std::string_view kSchema = "mne-cpp.window-layout/1";

    //=========================================================================================================
    /**
     * Takes over the window management of a shell and reads the person's settings.
     *
     * @param[in] shell     The shell; it outlives the layout. The workspace's callbacks hide_requested and arranged
     *                      are chained to the ones it has.
     * @param[in] file      Where the person's changes are kept; empty to keep them only while the window lives.
     *
     * @since 3.0.0
     */
    explicit WindowLayout(WorkbenchShell& shell, std::filesystem::path file = {});

    /** Disconnects the host (set_host(nullptr)). @since 3.0.0 */
    ~WindowLayout();

    WindowLayout(const WindowLayout&) = delete;
    WindowLayout& operator=(const WindowLayout&) = delete;
    WindowLayout(WindowLayout&&) = delete;
    WindowLayout& operator=(WindowLayout&&) = delete;

    /** @return The shell. @since 3.0.0 */
    [[nodiscard]] WorkbenchShell& shell() noexcept;

    /** @return The settings file; empty for none. @since 3.0.0 */
    [[nodiscard]] const std::filesystem::path& file() const noexcept;

    //=========================================================================================================
    /**
     * @param[in] steps     What each step shows.
     *
     * @since 3.0.0
     */
    void set_steps(std::vector<StepLayout> steps);

    //=========================================================================================================
    /**
     * Sets the arrangement of every tile the steps hide some of; the workspace is changed by enter().
     *
     * @param[in] layout    A layout of every tile of the workspace.
     *
     * @since 3.0.0
     */
    void set_base(TileLayout layout);

    /** @return Whether a base layout was set. @since 3.0.0 */
    [[nodiscard]] bool has_base() const noexcept;

    /** @return The base layout; none if none was set. @since 3.0.0 */
    [[nodiscard]] const std::optional<TileLayout>& base() const noexcept;

    //=========================================================================================================
    /**
     * Shows a step: the person's layout of it, else its declaration on the base layout, and its side panel as the
     * person left it.
     *
     * @param[in] step  The step; empty for none (every tile, nothing remembered).
     *
     * @since 3.0.0
     */
    void enter(const std::string& step);

    /** Shows the current step again, e.g. after the tiles were made anew. @since 3.0.0 */
    void apply();

    /** @return The current step; empty for none. @since 3.0.0 */
    [[nodiscard]] const std::string& step() const noexcept;

    //=========================================================================================================
    /**
     * Hides a tile in the current step.
     *
     * @param[in] tile  The tile.
     *
     * @return Whether it was shown in the layout.
     *
     * @since 3.0.0
     */
    bool hide(const std::string& tile);

    //=========================================================================================================
    /**
     * Shows a hidden tile in the current step.
     *
     * @param[in] tile  The tile.
     *
     * @return Whether it was hidden.
     *
     * @since 3.0.0
     */
    bool show(const std::string& tile);

    /** Shows the current step as declared, forgetting the person's changes of it. @since 3.0.0 */
    void reset();

    /**
     * Shows the tiles the person undocks in windows of @p host (WorkbenchHost::show_detached_tiles()) and opens the
     * windows the current step remembers on screens that are still connected; nullptr remembers where the windows
     * are, closes them and docks their tiles. Disconnect before the host goes.
     * @param[in] host The host, not owned. @param[in] metrics Text metrics of the windows; nullptr keeps theirs. @since 3.0.0
     */
    void set_host(WorkbenchHost* host, const TextMetrics* metrics = nullptr);

    /** @return Whether tiles can be undocked: a host shows windows (set_host()). @since 3.0.0 */
    [[nodiscard]] bool can_undock() const noexcept;

    /** @param[in] tile A tile. @return Whether it is undocked, in a window of its own. @since 3.0.0 */
    [[nodiscard]] bool is_undocked(const std::string& tile) const;

    /** Undocks a tile of the layout into a window of its own, where the step last had it if that screen is connected. @param[in] tile The tile. @return Whether it got a window. @since 3.0.0 */
    bool undock(const std::string& tile);

    /** Docks an undocked tile where it was; the step keeps where its window was. @param[in] tile The tile. @return Whether it was undocked. @since 3.0.0 */
    bool dock(const std::string& tile);

    //=========================================================================================================
    /**
     * @param[in] mode  When the inspector opens; kept in the settings.
     *
     * @since 3.0.0
     */
    void set_inspector_mode(InspectorMode mode);

    //=========================================================================================================
    /**
     * Closes or opens the inspector as its toggle does (WorkbenchShell::set_inspector_shown()); a closed inspector
     * stays closed in every step and the next time the application starts, until the person opens it.
     *
     * @param[in] shown     Whether it is shown.
     *
     * @since 3.0.0
     */
    void set_inspector_shown(bool shown);

    //=========================================================================================================
    /**
     * Opens or collapses the side panel of the current step.
     *
     * @param[in] shown     Whether it is shown.
     *
     * @return Whether the step has a side panel.
     *
     * @since 3.0.0
     */
    bool set_side_panel_shown(bool shown);

    //=========================================================================================================
    /**
     * Gathers every tile of the layout as tabs into one stack (TileWorkspace::gather_into()); undoable.
     *
     * @param[in] tile  A tile of that stack; empty for the focused tile's.
     *
     * @return Whether the layout changed.
     *
     * @since 3.0.0
     */
    bool consolidate(const std::string& tile = {});

    //=========================================================================================================
    /**
     * Places every tile of the layout in a stack of its own in columns, rows or a grid (TileWorkspace::tile_all());
     * undoable.
     *
     * @param[in] grid  How.
     *
     * @return Whether the layout changed.
     *
     * @since 3.0.0
     */
    bool tile_all(TileGrid grid);

    //=========================================================================================================
    /**
     * Moves a tile beside or onto another as dragging its tab does (TileWorkspace::move_tile()); undoable.
     *
     * @param[in] tile      The tile.
     * @param[in] target    The tile it goes beside or behind.
     * @param[in] side      Where.
     * @param[in] index     For DockSide::Center the tab position, -1 for the end.
     *
     * @return Whether the layout changed.
     *
     * @since 3.0.0
     */
    bool move(const std::string& tile, const std::string& target, DockSide side, int index = -1);

    /** Undocks every tile of the layout into a window of its own; one undoable change. @return The tiles undocked; none without a host. @since 3.0.0 */
    std::vector<std::string> float_all();

    /** Docks every undocked tile where it was; one undoable change. @return The tiles docked. @since 3.0.0 */
    std::vector<std::string> dock_all();

    //=========================================================================================================
    /**
     * Takes a command of the shell: "arrange.reset" resets the step; "arrange.tabs" (consolidate()),
     * "arrange.columns", "arrange.rows", "arrange.grid" (tile_all()), "arrange.float_all", "arrange.dock_all",
     * "arrange.next" and "arrange.previous" (TileWorkspace::cycle_focus()) arrange the tiles; the other "arrange.*"
     * commands (also those of the panel toggles and their shortcuts), "side.close", "inspector.close" and "rail.*",
     * which the shell carried out, are remembered. What the person arranges with the workspace's controls (a tab
     * dragged, a divider moved, a stack merged in a tile's menu) is undoable too.
     *
     * @param[in] command   A command the shell reported.
     *
     * @return Whether the command was a layout command and is done ("arrange.*").
     *
     * @since 3.0.0
     */
    bool handle_command(const std::string& command);

    //=========================================================================================================
    /**
     * @param[in] hook  Receives every change a person or a command made with how to take it back; empty for none.
     *
     * @since 3.0.0
     */
    void set_undo_hook(UndoHook hook);

    //=========================================================================================================
    /**
     * @return The window's layout as JSON: {"step", "tiles": [{"id", "title", "visible", "hidden", "undocked",
     *         "window" ({"screen", "x", "y", "width", "height"} of an undocked tile, if the host tells), "focused",
     *         "maximised", "in_step"}], "can_undock", "side_panel": {"available", "shown", "title"}, "inspector":
     *         {"mode", "shown", "closed" (by the person), "unseen" (new content while closed), "title"}, "changed"
     *         (whether the person changed the step), "layout"}.
     *
     * @since 3.0.0
     */
    [[nodiscard]] JSONObject to_json() const;

    //=========================================================================================================
    /**
     * Adds View › Tiles to a window's menus: every tile of the current step, then every other tile that is shown,
     * checked while it is shown; choosing one shows or hides it ("arrange.tile.<id>", as the layout popover), so a
     * hidden tile comes back with one click. An undocked tile is checked; its window docks it.
     *
     * @param[in, out] menus    The window's menus with a top-level "View" menu; without one nothing is added.
     *
     * @since 3.0.0
     */
    void add_tile_menu(std::vector<MenuItemDescription>& menus) const;

    /** @return What View › Tiles shows, as a value that changes with it (add_tile_menu()). @since 3.0.0 */
    [[nodiscard]] std::size_t tile_menu_state() const;

private:
    struct Memory
    {
        std::optional<std::string> layout;
        std::optional<bool> side_panel;
        std::map<std::string, WindowPlacement> windows;
        bool operator==(const Memory&) const = default;
    };

    TileLayout declared() const;
    const StepLayout* declaration() const;
    void arrange(bool carry);
    void restore_windows();
    void place(const std::string& tile);
    bool keep_windows(Memory& memory) const;
    void remember();
    void remember_side_panel();
    void load();
    void save() const;
    /** Sets a flag while a method of the layout changes the workspace, whose notes say what it did. */
    struct Operating
    {
        explicit Operating(bool& flag)
        : m_flag(flag)
        , m_was(std::exchange(flag, true))
        {
        }
        ~Operating()
        {
            m_flag = m_was;
        }
        Operating(const Operating&) = delete;
        Operating& operator=(const Operating&) = delete;
        bool& m_flag;
        bool m_was;
    };

    void note(const std::string& label, const std::string& step, const Memory& before);
    void note_layout(const std::string& label, const TileLayout& before);
    void note_inspector(InspectorMode before, bool closedBefore);
    std::string m_dockState; // The dock as last remembered, compact JSON
    void take_inspector();

    WorkbenchShell& m_shell;
    std::filesystem::path m_file;
    std::vector<StepLayout> m_steps;
    std::optional<TileLayout> m_base;
    std::string m_step;
    std::map<std::string, Memory> m_memory;
    InspectorMode m_mode = InspectorMode::Automatic;
    bool m_inspectorClosed = false;
    UndoHook m_undo;
    WorkbenchHost* m_host = nullptr;
    std::shared_ptr<bool> m_alive;
    std::string m_current;  /**< The workspace's layout as JSON, after its last change. */
    std::string m_previous; /**< The layout before its last change. */
    bool m_applying = false;
    bool m_operating = false; /**< A method of the layout changes the workspace and notes it. */
    bool m_batch = false;     /**< Several changes are noted as one. */
};

} // namespace mne::viz

#endif // VIZ_WINDOW_LAYOUT_H
