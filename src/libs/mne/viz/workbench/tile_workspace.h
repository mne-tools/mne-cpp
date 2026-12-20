//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     tile_workspace.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    TileWorkspace: a render-surface client that shows child clients as tiles in a TileLayout, with tile
 *           chrome, quick-control groups, dragging, maximise, hide and detach.
 */

#ifndef VIZ_TILE_WORKSPACE_H
#define VIZ_TILE_WORKSPACE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "chrome_painter.h"
#include "hit_regions.h"
#include "icons.h"
#include "popup_menu.h"
#include "surface_compositor.h"
#include "tile_layout.h"
#include <mne/viz/figures/text_metrics.h>
#include <mne/viz/figures/theme.h>
#include <mne/viz/host/render_surface.h>
#include <mne/viz/viz_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

class Canvas;
class DetachedTileView;
class ToolTarget;

//=============================================================================================================
/**
 * @brief A compact control floating over a tile's content: a toggle, a stepper with a value, a short choice or an
 * action. Quick-control groups give the few settings a view needs at hand (scale, time window, filter on/off).
 *
 * @snippet ex_viz_workbench/mockups.cpp tile_workspace_usage
 *
 * @since 3.0.0
 */
struct QuickControl
{
    /** What the control is. */
    enum class Kind
    {
        Toggle,  /**< On or off, e.g. "Filter". */
        Stepper, /**< A value with − and + buttons, e.g. "10 s". */
        Choice,  /**< Up to four short options as a segmented control. */
        Action   /**< An icon button. */
    };

    std::string id;                   /**< Reported with every change. */
    Kind kind = Kind::Toggle;         /**< What it is. */
    std::string label;                /**< Short label, e.g. "Scale". */
    std::optional<Icon> icon;         /**< Icon of toggles and actions. */
    std::string value;                /**< Shown value of steppers, e.g. "50 fT". */
    bool on = false;                  /**< State of toggles. */
    std::vector<std::string> options; /**< Options of choices. */
    int selected = 0;                 /**< Selected option of choices. */
    bool enabled = true;              /**< Whether it reacts. */
    std::string tooltip;              /**< Longer explanation. */
    std::string reason;               /**< While disabled: why, and what makes it available; its tooltip then (since 3.0.0). */
};

//=============================================================================================================
/**
 * @brief What a user did to a quick control.
 *
 * @since 3.0.0
 */
enum class QuickControlAction
{
    Toggle,    /**< Switched a toggle. */
    Decrement, /**< Pressed − of a stepper. */
    Increment, /**< Pressed + of a stepper. */
    Select,    /**< Chose an option; the value is its index. */
    Trigger    /**< Pressed an action. */
};

//=============================================================================================================
/**
 * @brief A view in the workspace: a child client with a title, a stream badge, view kinds and quick controls.
 *
 * @snippet ex_viz_workbench/mockups.cpp tile_workspace_usage
 *
 * @since 3.0.0
 */
struct WorkbenchTile
{
    std::string id;                                  /**< Unique id, also used in the layout. */
    std::string title;                               /**< Title in the header, e.g. "Raw data". */
    std::string badge;                               /**< Stream badge, e.g. "MEG 306 · 1 kHz". */
    Icon icon = Icon::Activity;                      /**< Icon before the title. */
    std::vector<std::string> view_kinds;             /**< Kinds of view the tile can switch between, e.g. "Traces", "Spectrum". */
    int view_kind = 0;                               /**< The shown kind. */
    RenderSurfaceClient* client = nullptr;           /**< The content; it outlives the tile. nullptr shows an empty state. */
    std::vector<QuickControl> quick_controls;        /**< Controls of the view in its header, right of the title; those without room are in its overflow menu. */
    std::vector<MenuItemDescription> menu;           /**< Entries of the overflow menu before the standard ones. */
    StatusSeverity status = StatusSeverity::Neutral; /**< Severity of the status chip. */
    std::string status_text;                         /**< Status chip in the header, e.g. "Live"; empty for none. */
    bool closable = true;                            /**< Whether the tile can be closed. */
    std::string short_title;                         /**< Title of a narrow tile, e.g. "Topo"; empty to shorten the title. @since 3.0.0 */
    std::string short_badge;                         /**< Badge of a narrow tile, e.g. "48 avg", kept before the title; empty to shorten the badge to its first part, dropped before the title. @since 3.0.0 */
    ToolTarget* tools = nullptr;                     /**< What the tools of the palette do in the view; it outlives the tile. nullptr for a view no tool works on. @since 3.0.0 */
};

//=============================================================================================================
/**
 * @brief Shows child render-surface clients as tiles of a TileLayout: splits with draggable dividers, tab stacks
 * whose tabs are reordered and docked by dragging, maximise and restore, close, and detach into a window of the host.
 *
 * Every tile has a header (icon, title, stream badge, status chip, its quick controls, view-kind switcher, undock,
 * hide, maximise and overflow menu); nothing is drawn over its content. A hidden tile stays in the workspace and
 * returns where it was (show_tile()). A narrow header keeps the icon and gives up the rest in order of importance: the
 * undock button, the hide button (the overflow menu undocks and hides too), the short badge, the quick controls from the
 * last (the overflow menu lists them), the badge, the status, the title (to its first part, its short title, the maximise
 * button, a few letters, then the tooltip) and last the view-kind switcher, whose kinds the overflow menu then lists. A
 * stack of more than one tile shows a tab for each, which share the room down to a shortest width; the tabs that do not
 * fit then go into the list of a chevron, the shown one always in view. Dragging a tab shows a compass of drop targets
 * over the view under the pointer; out of the workspace it undocks. The workspace composes the frames of its children
 * with a SurfaceCompositor, routes input to the tile under the pointer (or the focused tile for keys) and gives each
 * child an EmbeddedSurface. Undocking (detaching) asks the host (Callbacks::detach_requested) to show detached_view()
 * in a window of its own; docking asks it (Callbacks::redock_requested) to close that window. An owner of the layout,
 * e.g. WindowLayout, takes both requests of the person first (Callbacks::undock_requested, dock_requested).
 *
 * @snippet ex_viz_workbench/mockups.cpp tile_workspace_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT TileWorkspace : public RenderSurfaceClient
{
public:
    //=========================================================================================================
    /**
     * @brief Notifications of user actions; all are optional.
     *
     * @since 3.0.0
     */
    struct Callbacks
    {
        std::function<void(const std::string& tile, int kind)> view_kind_changed;                                                     /**< A view kind was chosen. */
        std::function<void(const std::string& tile, const std::string& control, QuickControlAction action, int value)> quick_control; /**< A quick control was used. */
        std::function<void(const std::string& tile)> tile_closed;                                                                     /**< A tile was closed. */
        std::function<void(const std::string& tile)> detach_requested;                                                                /**< Show detached_view(tile) in a window of its own. */
        std::function<void(const std::string& tile)> redock_requested;                                                                /**< Close the tile's window; the tile is docked again. */
        std::function<void(const std::string& tile, const std::string& item)> menu_item;                                              /**< A custom overflow entry was chosen. */
        std::function<void()> layout_changed;                                                                                         /**< Tiles were moved, resized, maximised, hidden or closed. */
        std::function<void(const std::string& tile)> hide_requested;                                                                  /**< The hide button or menu entry of a tile was used; without it the tile hides at once. @since 3.0.0 */
        std::function<void()> arranged;                                                                                               /**< The person changed the layout with the workspace's controls (after layout_changed). @since 3.0.0 */
        std::function<void(const std::string& tile)> undock_requested;                                                                /**< The Undock button or menu entry of a tile was used; without it the tile is detached at once. @since 3.0.0 */
        std::function<void(const std::string& tile)> dock_requested;                                                                  /**< The Dock button or menu entry of a detached tile, the layout popover or the closed window asks to dock it; without it redock_requested, else redock(), docks it. @since 3.0.0 */
        std::function<bool(const std::string& command, const std::string& tile)> arrange_requested;                                   /**< An entry of a tile's menu arranges every view: "arrange.tabs" (into the tile's stack), "arrange.columns", "arrange.rows", "arrange.grid", "arrange.float_all", "arrange.reset"; returns whether it was taken, else the workspace arranges what it can itself. @since 3.0.0 */
    };

    //=========================================================================================================
    /**
     * Makes an empty workspace.
     *
     * @param[in] theme     The design tokens.
     *
     * @since 3.0.0
     */
    explicit TileWorkspace(Theme theme = Theme::light());

    //=========================================================================================================
    /**
     * Detaches the children.
     *
     * @since 3.0.0
     */
    ~TileWorkspace() override;

    TileWorkspace(const TileWorkspace&) = delete;
    TileWorkspace& operator=(const TileWorkspace&) = delete;

    //=========================================================================================================
    /**
     * Sets the design tokens.
     *
     * @param[in] theme     The tokens.
     *
     * @since 3.0.0
     */
    void set_theme(Theme theme);

    /** @return The design tokens. @since 3.0.0 */
    const Theme& theme() const;

    //=========================================================================================================
    /**
     * Sets the callbacks.
     *
     * @param[in] callbacks     The callbacks.
     *
     * @since 3.0.0
     */
    void set_callbacks(Callbacks callbacks);

    /** @return The callbacks, so a host can chain its own to them. @since 3.0.0 */
    const Callbacks& callbacks() const;

    //=========================================================================================================
    /**
     * Adds a tile to the layout.
     *
     * @param[in] tile      The tile; its id is unique.
     * @param[in] target    Tile it is placed relative to; empty for the whole layout.
     * @param[in] side      Where it goes relative to @p target.
     *
     * @return Whether it was added.
     *
     * @since 3.0.0
     */
    bool add_tile(WorkbenchTile tile, const std::string& target = {}, DockSide side = DockSide::Center);

    //=========================================================================================================
    /**
     * Removes a tile; its client is detached.
     *
     * @param[in] id    The tile.
     *
     * @return Whether it existed.
     *
     * @since 3.0.0
     */
    bool remove_tile(const std::string& id);

    //=========================================================================================================
    /**
     * @param[in] id    A tile id.
     *
     * @return The tile, or nullptr.
     *
     * @since 3.0.0
     */
    const WorkbenchTile* tile(const std::string& id) const;

    //=========================================================================================================
    /**
     * Changes a tile, e.g. its badge, status or quick controls, keeping its place in the layout.
     *
     * @param[in] tile  The tile with the id of an existing one.
     *
     * @return Whether the tile exists.
     *
     * @since 3.0.0
     */
    bool update_tile(WorkbenchTile tile);

    /** @return The layout; change it through the workspace so that it redraws. @since 3.0.0 */
    const TileLayout& layout() const;

    //=========================================================================================================
    /**
     * Replaces the layout, e.g. one read from a project; tiles the layout names must have been added.
     *
     * @param[in] layout    The layout.
     *
     * @return Whether every tile of @p layout is known.
     *
     * @since 3.0.0
     */
    bool set_layout(TileLayout layout);

    //=========================================================================================================
    /**
     * Moves a tile, as a drag would.
     *
     * @param[in] id        The tile.
     * @param[in] target    The tile it is dropped on.
     * @param[in] side      Where it goes.
     * @param[in] index     Tab position for DockSide::Center, -1 for the end.
     *
     * @return Whether the layout changed.
     *
     * @since 3.0.0
     */
    bool move_tile(const std::string& id, const std::string& target, DockSide side, int index = -1);

    //=========================================================================================================
    /**
     * Gathers every tile of the layout as tabs into the stack of one tile (TileLayout::gather_into()), e.g. "Merge all
     * views into this stack" of its menu or Window › Arrange › Consolidate All to Tabs.
     *
     * @param[in] id    The tile.
     *
     * @return Whether the layout changed.
     *
     * @since 3.0.0
     */
    bool gather_into(const std::string& id);

    //=========================================================================================================
    /**
     * Places every tile of the layout in a stack of its own (TileLayout::tile_all()), e.g. Window › Arrange › Tile All
     * in Columns.
     *
     * @param[in] grid  Columns, rows or a grid.
     *
     * @return Whether the layout changed.
     *
     * @since 3.0.0
     */
    bool tile_all(TileGrid grid);

    //=========================================================================================================
    /**
     * Gives the focus to the next or previous tile in tab order (depth-first, every tab of a stack in turn) and shows
     * it, as Ctrl+Tab and Ctrl+Shift+Tab do.
     *
     * @param[in] step  1 for the next tile, -1 for the previous one.
     *
     * @return The tile focused now; empty without tiles.
     *
     * @since 3.0.0
     */
    std::string cycle_focus(int step);

    //=========================================================================================================
    /**
     * @param[in] available     Whether the host shows tiles in windows of their own, so a tab dragged out of the
     *                          workspace undocks; true by default.
     *
     * @since 3.0.0
     */
    void set_undock_available(bool available);

    //=========================================================================================================
    /**
     * Gives a tile the focus and shows it in its stack.
     *
     * @param[in] id    The tile.
     *
     * @return Whether it is in the layout.
     *
     * @since 3.0.0
     */
    bool focus_tile(const std::string& id);

    //=========================================================================================================
    /**
     * Maximises a tile, or restores the layout if it is maximised.
     *
     * @param[in] id    The tile.
     *
     * @return Whether it is in the layout.
     *
     * @since 3.0.0
     */
    bool toggle_maximised(const std::string& id);

    //=========================================================================================================
    /**
     * Hides a tile: it leaves the layout and keeps its place to return to.
     *
     * @param[in] id    The tile.
     *
     * @return Whether it was in the layout.
     *
     * @since 3.0.0
     */
    bool hide_tile(const std::string& id);

    //=========================================================================================================
    /**
     * Shows a hidden tile where it was.
     *
     * @param[in] id    The tile.
     *
     * @return Whether it was hidden.
     *
     * @since 3.0.0
     */
    bool show_tile(const std::string& id);

    //=========================================================================================================
    /**
     * @param[in] id    A tile.
     *
     * @return Whether it is hidden.
     *
     * @since 3.0.0
     */
    bool is_hidden(const std::string& id) const;

    //=========================================================================================================
    /**
     * @return Every tile of the workspace - in the layout, hidden or detached - in the order they were added.
     *
     * @since 3.0.0
     */
    const std::vector<std::string>& tile_ids() const;

    //=========================================================================================================
    /**
     * Takes a tile out of the layout and asks the host to show it in a window of its own.
     *
     * @param[in] id    The tile.
     *
     * @return Whether it was in the layout.
     *
     * @since 3.0.0
     */
    bool detach(const std::string& id);

    //=========================================================================================================
    /**
     * Docks a detached tile again; hosts call it when the tile's window closes.
     *
     * @param[in] id    The tile.
     *
     * @return Whether it was detached.
     *
     * @since 3.0.0
     */
    bool redock(const std::string& id);

    /** @param[in] id A detached tile. @return The client that shows the tile with its header in a window of its own, or nullptr if it is not detached. @since 3.0.0 */
    RenderSurfaceClient* detached_view(const std::string& id);

    /** @param[in] id A detached tile. Asks to dock it as its Dock button does: Callbacks::dock_requested, else redock_requested, else redock(). @since 3.0.0 */
    void request_dock(const std::string& id);

    //=========================================================================================================
    /**
     * Closes a tile as its close button does.
     *
     * @param[in] id    The tile.
     *
     * @return Whether it was closed.
     *
     * @since 3.0.0
     */
    bool close_tile(const std::string& id);

    //=========================================================================================================
    /**
     * @param[in] id    A tile.
     *
     * @return Where its content is shown in the workspace, if it is visible.
     *
     * @since 3.0.0
     */
    std::optional<Rect> content_rect(const std::string& id) const;

    //=========================================================================================================
    /**
     * @param[in] id    A region id, e.g. "tile:raw:maximise".
     *
     * @return Where the region was drawn last, for tests and automation.
     *
     * @since 3.0.0
     */
    std::optional<Rect> region_rect(const std::string& id);

    //=========================================================================================================
    /**
     * Uses a control of a tile as a click does, for automation (ui.controls.set): a quick control
     * ("qc:<tile>:<control>", a stepper's "...:dec" or "...:inc", a choice's "...:opt:<index>"), a view kind
     * ("tile:<tile>:kind:<index>") or an entry of the tile's overflow menu ("menu:<tile>:<entry>").
     *
     * @param[in] region    The control.
     *
     * @return Whether the tile has the control and it is enabled.
     *
     * @since 3.0.0
     */
    bool use_control(const std::string& region);

    //=========================================================================================================
    /**
     * @return The layout's stacks and dividers in the current size.
     *
     * @since 3.0.0
     */
    TileArrangement arrangement() const;

    //=========================================================================================================
    /**
     * Sets the workspace's size without a host, e.g. for headless rendering.
     *
     * @param[in] width     Width in logical units.
     * @param[in] height    Height in logical units.
     *
     * @since 3.0.0
     */
    void set_view_size(double width, double height);

    //=========================================================================================================
    /**
     * Sets the text shown when no tile is open.
     *
     * @param[in] title     Headline, e.g. "No views open".
     * @param[in] hint      A line below it.
     *
     * @since 3.0.0
     */
    void set_empty_text(std::string title, std::string hint);

    void attach(RenderSurface* surface) override;
    void resize(const RenderSurfaceSize& size) override;
    bool handle_pointer(const PointerEvent& event) override;
    bool handle_wheel(const WheelEvent& event) override;
    bool handle_key(const KeyEvent& event) override;
    bool handle_text_editing(const TextEditingEvent& event) override;
    bool tick(std::int64_t now_ms) override;
    void set_text_metrics(const TextMetrics* metrics) override;
    std::string tooltip(double x, double y) const override;
    GPUFrame frame(const GPUFrameTarget& target) override;
    const GPUResources& resources() const override;

private:
    friend class DetachedTileView;

    struct TileState
    {
        WorkbenchTile tile;
        std::unique_ptr<EmbeddedSurface> surface;
        Rect content;
        RenderSurfaceSize size;
        std::unique_ptr<DetachedTileView> detached;
        bool kinds_in_menu = false;  /**< The header had no room for the view-kind switcher. */
        std::size_t quick_shown = 0; /**< The quick controls the header had room for, from the first; the menu lists the others. */
    };

    struct Drag
    {
        enum class Kind
        {
            None,
            Pending,
            Tab,
            Divider,
            Child
        };
        Kind kind = Kind::None;
        std::string tile;
        Point start;
        Point current;
        TileDividerSlot divider;
        std::string target;
        DockSide side = DockSide::Center;
        int index = -1;
        Rect indicator;        // Where the view goes
        Rect stack;            // The stack under the pointer
        double caret = -1.0;   // Between the tabs of the header under the pointer: where the new tab goes; negative for none
        bool compass = false;  // The stack under the pointer shows the drop compass
        bool floating = false; // Out of the workspace: the view undocks into a window
        std::string label;     // What a drop does
    };

    void invalidate();
    void attach_child(TileState& state);
    void detach_child(TileState& state);
    TileState* state(const std::string& id);
    const TileState* state(const std::string& id) const;
    void layout_children();
    void draw_base(Canvas& canvas);
    void draw_header(const ChromePainter& painter, const TileStackSlot& stack, bool focused);
    DisplayList draw_corners(const Rect& content) const;
    DisplayList draw_drag_overlay(const Rect& layer) const;
    ControlState control_state(const std::string& id, bool enabled = true) const;
    void activate_region(const std::string& id);
    void request_hide(const std::string& tile);
    void request_undock(const std::string& tile);
    void close_window(TileState& state);
    void open_tile_menu(const std::string& tile, const Rect& anchor);
    void open_stack_menu(const std::string& tile, const Rect& anchor);
    void choose_menu_item(const std::string& chosen);
    void update_drop_target(Point p);
    void changed_layout();
    std::string child_at(Point p) const;
    void forward_pointer(const std::string& tile, const PointerEvent& event);
    bool handle_pointer_event(const PointerEvent& event);
    bool handle_key_event(const KeyEvent& event);

    Theme m_theme;
    Callbacks m_callbacks;
    TileLayout m_layout;
    std::map<std::string, TileState> m_tiles;
    std::vector<std::string> m_order;
    ApproximateTextMetrics m_approximateMetrics;
    const TextMetrics* m_metrics = &m_approximateMetrics;
    SurfaceCompositor m_compositor;
    HitRegions m_regions;
    HitRegions m_overlayRegions;
    PopupMenu m_menu;
    std::string m_menuTile;
    Drag m_drag;
    std::string m_hovered;
    std::string m_pressed;
    std::string m_focusRegion;
    std::string m_pointerChild;
    std::string m_emptyTitle = "No views open";
    std::string m_emptyHint = "Open a view from the palette or drag one from the side panel.";
    double m_width = 0.0;
    double m_height = 0.0;
    std::uint64_t m_revision = 1;
    bool m_laidOut = false;
    bool m_byUser = false;
    bool m_undockAvailable = true;
};

//=============================================================================================================
/**
 * @brief A detached (undocked) tile in a window of its own: the tile's title bar - icon, title, badge, status, a Dock
 * button and its menu - over its content, the same view as in the workspace, in the workspace's theme.
 *
 * Made and owned by TileWorkspace::detached_view(); hosts show it like any other client.
 *
 * @snippet ex_viz_workbench/main.cpp detached_tiles_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT DetachedTileView : public RenderSurfaceClient
{
public:
    //=========================================================================================================
    /**
     * Shows a tile of a workspace.
     *
     * @param[in] workspace     The workspace; it outlives the view.
     * @param[in] id            The detached tile.
     *
     * @since 3.0.0
     */
    DetachedTileView(TileWorkspace& workspace, std::string id);

    //=========================================================================================================
    /**
     * Detaches the tile's client.
     *
     * @since 3.0.0
     */
    ~DetachedTileView() override;

    DetachedTileView(const DetachedTileView&) = delete;
    DetachedTileView& operator=(const DetachedTileView&) = delete;

    /** @return The tile's id. @since 3.0.0 */
    const std::string& id() const;

    /** @return Where the Dock button was drawn last. @since 3.0.0 */
    Rect dock_button() const;

    /** @return Where the button of the tile's menu (view kinds, the tile's own entries, Dock) was drawn last. @since 3.0.0 */
    Rect menu_button() const;

    void attach(RenderSurface* surface) override;
    void resize(const RenderSurfaceSize& size) override;
    bool handle_pointer(const PointerEvent& event) override;
    bool handle_wheel(const WheelEvent& event) override;
    bool handle_key(const KeyEvent& event) override;
    bool handle_text_editing(const TextEditingEvent& event) override;
    bool tick(std::int64_t now_ms) override;
    std::string tooltip(double x, double y) const override;
    GPUFrame frame(const GPUFrameTarget& target) override;
    const GPUResources& resources() const override;

private:
    RenderSurfaceClient* client() const;
    void open_menu();
    void choose(const std::string& item);
    void request_frame();

    TileWorkspace& m_workspace;
    std::string m_id;
    EmbeddedSurface m_surface;
    SurfaceCompositor m_compositor;
    RenderSurfaceSize m_size;
    Rect m_content;
    Rect m_dockButton;
    Rect m_menuButton;
    PopupMenu m_menu;
    HitRegions m_regions;         /**< The tile's quick controls in the title bar. */
    std::string m_hovered;        /**< The quick control under the pointer. */
    std::string m_pressed;        /**< The quick control pressed. */
    std::size_t m_quickShown = 0; /**< The quick controls the title bar has room for; the menu lists the others. */
    bool m_dockHovered = false;
    bool m_menuHovered = false;
    bool m_childPressed = false;
    std::uint64_t m_revision = 1;
};

} // namespace mne::viz

#endif // VIZ_TILE_WORKSPACE_H
