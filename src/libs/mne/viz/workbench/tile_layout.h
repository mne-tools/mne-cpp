//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     tile_layout.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    TileLayout: the layout tree of a workbench (splits and tab stacks of tiles), with maximise, detach, hide and
 *           a JSON form.
 */

#ifndef VIZ_TILE_LAYOUT_H
#define VIZ_TILE_LAYOUT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/figures/geometry.h>
#include <mne/viz/viz_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <optional>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief Where a tile goes relative to another: beside it in a new split, or as a tab of its stack.
 *
 * @since 3.0.0
 */
enum class DockSide
{
    Left,   /**< To the left, in a horizontal split. */
    Right,  /**< To the right, in a horizontal split. */
    Top,    /**< Above, in a vertical split. */
    Bottom, /**< Below, in a vertical split. */
    Center  /**< As a tab of the same stack. */
};

//=============================================================================================================
/**
 * @brief Direction of a split.
 *
 * @since 3.0.0
 */
enum class SplitOrientation
{
    Horizontal, /**< Children side by side, divided by vertical lines. */
    Vertical    /**< Children one above the other, divided by horizontal lines. */
};

//=============================================================================================================
/**
 * @brief How TileLayout::tile_all() places every tile of the layout in a stack of its own.
 *
 * @since 3.0.0
 */
enum class TileGrid
{
    Columns, /**< Side by side, of equal width. */
    Rows,    /**< One above the other, of equal height. */
    Grid     /**< In rows of ceil(sqrt(n)) columns, filled row by row; the last row may have fewer, as wide. */
};

//=============================================================================================================
/**
 * @brief A stack of tabbed tiles placed in a rectangle by TileLayout::arrange().
 *
 * @snippet ex_viz_workbench/main.cpp tile_layout_usage
 *
 * @since 3.0.0
 */
struct TileStackSlot
{
    Rect rect;                      /**< Rectangle of the stack, header included. */
    std::vector<std::string> tiles; /**< Tiles in tab order. */
    int active = 0;                 /**< Index of the shown tile. */
};

//=============================================================================================================
/**
 * @brief A draggable divider between two children of a split, placed by TileLayout::arrange().
 *
 * @snippet ex_viz_workbench/main.cpp tile_layout_usage
 *
 * @since 3.0.0
 */
struct TileDividerSlot
{
    Rect rect;                                                   /**< The gap between the two children; the drag handle. */
    std::vector<int> path;                                       /**< Child indices from the root to the split. */
    int index = 0;                                               /**< The divider lies between child index and index + 1. */
    SplitOrientation orientation = SplitOrientation::Horizontal; /**< Direction of the split. */
    double first_start = 0.0;                                    /**< Start of child index along the split. */
    double pair_size = 0.0;                                      /**< Size of child index and index + 1 together, gap excluded. */
    double extent = 0.0;                                         /**< Size of all children together, gaps excluded. */
};

//=============================================================================================================
/**
 * @brief Stacks and dividers of a layout in a rectangle.
 *
 * @snippet ex_viz_workbench/main.cpp tile_layout_usage
 *
 * @since 3.0.0
 */
struct TileArrangement
{
    std::vector<TileStackSlot> stacks;     /**< Stacks in depth-first order. */
    std::vector<TileDividerSlot> dividers; /**< Dividers; none while a tile is maximised. */
};

//=============================================================================================================
/**
 * @brief The layout tree of a workbench: splits (horizontal or vertical, with weights) whose leaves are tab stacks
 * of tiles named by id.
 *
 * Tiles are added beside or onto other tiles, moved, closed, maximised, detached into windows of their own and
 * docked again where they were, and hidden and shown again where they were. Empty stacks and splits with one child
 * collapse. The layout is stored as JSON, e.g. in the application section of an MNA project ("hidden" may be left
 * out):
 *
 * @code
 * {"version": 1, "focus": "raw", "maximised": "",
 *  "root": {"split": "horizontal", "weights": [0.62, 0.38],
 *           "children": [{"tabs": ["raw"], "active": 0}, {"tabs": ["butterfly", "topo"], "active": 1}]},
 *  "detached": [{"tile": "hpi", "anchor": "raw", "side": "bottom"}],
 *  "hidden": [{"tile": "spectrum", "anchor": "butterfly", "side": "center"}]}
 * @endcode
 *
 * @snippet ex_viz_workbench/main.cpp tile_layout_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT TileLayout
{
public:
    //=========================================================================================================
    /**
     * @brief A tile out of the layout, detached into a window of its own or hidden, and where it returns.
     *
     * @since 3.0.0
     */
    struct ParkedTile
    {
        std::string tile;                /**< The tile. */
        std::string anchor;              /**< Tile it was next to, empty for none. */
        DockSide side = DockSide::Right; /**< Side of the anchor it returns to. */
    };

    //=========================================================================================================
    /**
     * Adds a tile.
     *
     * @param[in] tile      Id of the new tile; ids are unique.
     * @param[in] target    Tile it is placed relative to; empty for the whole layout.
     * @param[in] side      Where it goes relative to @p target.
     * @param[in] index     For DockSide::Center the tab position, -1 after the shown tab.
     *
     * @return Whether it was added (false for a known id or an unknown target).
     *
     * @since 3.0.0
     */
    bool add_tile(const std::string& tile, const std::string& target = {}, DockSide side = DockSide::Center, int index = -1);

    //=========================================================================================================
    /**
     * Removes a tile; an empty stack and a split with one child left collapse.
     *
     * @param[in] tile  The tile.
     *
     * @return Whether it was in the layout.
     *
     * @since 3.0.0
     */
    bool remove_tile(const std::string& tile);

    //=========================================================================================================
    /**
     * Moves a tile beside or onto another tile, e.g. at the end of a drag.
     *
     * @param[in] tile      The tile.
     * @param[in] target    The tile it is dropped on.
     * @param[in] side      Where it goes relative to @p target.
     * @param[in] index     For DockSide::Center the tab position, -1 for the end.
     *
     * @return Whether the layout changed.
     *
     * @since 3.0.0
     */
    bool move_tile(const std::string& tile, const std::string& target, DockSide side, int index = -1);

    //=========================================================================================================
    /**
     * Gathers every tile of the layout as tabs into the stack of one tile, e.g. "Consolidate All to Tabs": the tabs
     * of that stack first, then the others in depth-first order; the tile shown keeps the focus. Hidden and detached
     * tiles stay where they are.
     *
     * @param[in] tile  A tile of the layout.
     *
     * @return Whether the layout changed (false for an unknown tile or a layout of one stack).
     *
     * @since 3.0.0
     */
    bool gather_into(const std::string& tile);

    //=========================================================================================================
    /**
     * Places every tile of the layout in a stack of its own, in depth-first tab order, e.g. "Tile All in Columns";
     * the focused tile keeps the focus, a maximised one is restored. Hidden and detached tiles stay where they are.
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
     * @param[in] tile  A tile of the layout.
     *
     * @return The tiles of its stack in tab order; empty for a tile not in the layout.
     *
     * @since 3.0.0
     */
    std::vector<std::string> stack_of(const std::string& tile) const;

    //=========================================================================================================
    /**
     * Shows a tile in its stack and gives it the focus.
     *
     * @param[in] tile  The tile.
     *
     * @return Whether it is in the layout.
     *
     * @since 3.0.0
     */
    bool activate(const std::string& tile);

    //=========================================================================================================
    /**
     * @return The tile with the focus, empty for none.
     *
     * @since 3.0.0
     */
    const std::string& focused_tile() const;

    //=========================================================================================================
    /**
     * @param[in] tile  A tile id.
     *
     * @return Whether the tile is in the layout (not detached).
     *
     * @since 3.0.0
     */
    bool contains(const std::string& tile) const;

    //=========================================================================================================
    /**
     * @return The tiles in the layout in depth-first tab order.
     *
     * @since 3.0.0
     */
    std::vector<std::string> tiles() const;

    //=========================================================================================================
    /**
     * @return Whether no tile is in the layout.
     *
     * @since 3.0.0
     */
    bool empty() const;

    //=========================================================================================================
    /**
     * Shows one tile over the whole layout.
     *
     * @param[in] tile  The tile.
     *
     * @return Whether it is in the layout.
     *
     * @since 3.0.0
     */
    bool maximise(const std::string& tile);

    //=========================================================================================================
    /**
     * Shows all tiles again after maximise().
     *
     * @since 3.0.0
     */
    void restore();

    //=========================================================================================================
    /**
     * @return The maximised tile, empty for none.
     *
     * @since 3.0.0
     */
    const std::string& maximised() const;

    //=========================================================================================================
    /**
     * Takes a tile out of the layout into a window of its own, remembering where it docks again.
     *
     * @param[in] tile  The tile.
     *
     * @return Whether it was in the layout.
     *
     * @since 3.0.0
     */
    bool detach(const std::string& tile);

    //=========================================================================================================
    /**
     * Docks a detached tile where it was, or at the right of the layout if its neighbour is gone.
     *
     * @param[in] tile  The tile.
     *
     * @return Whether it was detached.
     *
     * @since 3.0.0
     */
    bool redock(const std::string& tile);

    //=========================================================================================================
    /**
     * @return The detached tiles.
     *
     * @since 3.0.0
     */
    const std::vector<ParkedTile>& detached() const;

    //=========================================================================================================
    /**
     * Takes a tile out of the layout without a window of its own, remembering where it is shown again.
     *
     * @param[in] tile  The tile.
     *
     * @return Whether it was in the layout.
     *
     * @since 3.0.0
     */
    bool hide(const std::string& tile);

    //=========================================================================================================
    /**
     * Shows a hidden tile where it was: beside or onto the tile it was next to, or the tile that one returns to
     * if it is hidden too, else at the right of the layout.
     *
     * @param[in] tile  The tile.
     *
     * @return Whether it was hidden.
     *
     * @since 3.0.0
     */
    bool show(const std::string& tile);

    //=========================================================================================================
    /**
     * @return The hidden tiles, the last hidden last.
     *
     * @since 3.0.0
     */
    const std::vector<ParkedTile>& hidden() const;

    //=========================================================================================================
    /**
     * @param[in] tile  A tile id.
     *
     * @return Whether the tile is hidden.
     *
     * @since 3.0.0
     */
    bool is_hidden(const std::string& tile) const;

    //=========================================================================================================
    /**
     * Places stacks and dividers in a rectangle.
     *
     * @param[in] area      The rectangle of the layout.
     * @param[in] gap       Width of the dividers between children.
     *
     * @return The stacks and dividers.
     *
     * @since 3.0.0
     */
    TileArrangement arrange(const Rect& area, double gap) const;

    //=========================================================================================================
    /**
     * Moves a divider.
     *
     * @param[in] divider   The divider, from arrange().
     * @param[in] position  The new centre of the divider along the split, in the coordinates of arrange().
     * @param[in] minimum   Smallest size of either child.
     *
     * @return Whether the weights changed.
     *
     * @since 3.0.0
     */
    bool drag_divider(const TileDividerSlot& divider, double position, double minimum = 96.0);

    //=========================================================================================================
    /**
     * @param[in] path  Child indices from the root to a split.
     *
     * @return The weights of the split's children, empty if @p path is no split.
     *
     * @since 3.0.0
     */
    std::vector<double> weights(const std::vector<int>& path) const;

    //=========================================================================================================
    /**
     * @return The layout as JSON (see the class description).
     *
     * @since 3.0.0
     */
    std::string to_json() const;

    //=========================================================================================================
    /**
     * Reads a layout written by to_json().
     *
     * @param[in] json  The JSON text.
     *
     * @return The layout, or none if the text is not a valid layout.
     *
     * @since 3.0.0
     */
    static std::optional<TileLayout> from_json(std::string_view json);

private:
    struct Node
    {
        bool split = false;
        SplitOrientation orientation = SplitOrientation::Horizontal;
        std::vector<double> weights;
        std::vector<Node> children;
        std::vector<std::string> tiles;
        int active = 0;
    };

    static bool find(const Node& node, const std::string& tile, std::vector<int>& path);
    std::optional<ParkedTile> park(const std::string& tile);
    bool unpark(const ParkedTile& record, const std::vector<ParkedTile>& others);
    Node* node_at(const std::vector<int>& path);
    const Node* node_at(const std::vector<int>& path) const;
    static void collect(const Node& node, std::vector<std::string>& tiles);
    static void normalise(Node& node);
    static void collapse(Node& node);
    void arrange_node(const Node& node, const Rect& rect, double gap, std::vector<int>& path, TileArrangement& out) const;

    std::optional<Node> m_root;
    std::string m_focus;
    std::string m_maximised;
    std::vector<ParkedTile> m_detached;
    std::vector<ParkedTile> m_hidden;
};

} // namespace mne::viz

#endif // VIZ_TILE_LAYOUT_H
