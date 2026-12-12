//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     popup_menu.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MenuItemDescription and PopupMenu: menus described as data, shown natively by hosts (menu bars) or drawn by
 *           the workbench (overflow menus, select boxes).
 */

#ifndef VIZ_POPUP_MENU_H
#define VIZ_POPUP_MENU_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "icons.h"
#include <mne/viz/figures/display_list.h>
#include <mne/viz/figures/geometry.h>
#include <mne/viz/figures/theme.h>
#include <mne/viz/views/input_event.h>
#include <mne/viz/viz_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

class Canvas;
class TextMetrics;

//=============================================================================================================
/**
 * @brief One entry of a menu: a command, a check item, a separator or a submenu.
 *
 * @snippet ex_viz_workbench/main.cpp workbench_host_usage
 *
 * @since 3.0.0
 */
struct MenuItemDescription
{
    std::string id;                            /**< Command id reported when chosen; empty for separators and submenus. */
    std::string label;                         /**< Shown text; for a top-level menu its title, e.g. "File". */
    std::string shortcut;                      /**< Shortcut in portable form, e.g. "Ctrl+K" (hosts show it natively). */
    std::optional<Icon> icon;                  /**< Icon before the label in drawn menus. */
    bool enabled = true;                       /**< Whether it can be chosen. */
    bool checkable = false;                    /**< Whether it shows a check mark state. */
    bool checked = false;                      /**< Whether its check mark is set. */
    bool separator = false;                    /**< Whether it is a separator line. */
    bool destructive = false;                  /**< Whether it destroys data (drawn in red). */
    std::vector<Color> swatch;                 /**< Colours of a gradient swatch after the label in drawn menus, e.g. of a colour map; none if empty. @since 3.0.0 */
    std::vector<MenuItemDescription> children; /**< Entries of a submenu or of a top-level menu. */
};

//=============================================================================================================
/**
 * @brief A drawn popup menu: a raised list of commands below an anchor, chosen by pointer or keyboard (arrows,
 * Home, End, Return, Escape). Used for overflow menus and select boxes; hosts with native menus show the same
 * descriptions natively.
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT PopupMenu
{
public:
    //=========================================================================================================
    /**
     * Opens the menu.
     *
     * @param[in] items     The entries; submenus are shown flat.
     * @param[in] anchor    The control that opened it; the menu opens below (or above) it.
     * @param[in] bounds    The rectangle the menu stays inside.
     * @param[in] theme     Tokens for the metrics.
     * @param[in] metrics   Metrics of the text.
     * @param[in] min_width Smallest width, e.g. the width of a select box.
     *
     * @since 3.0.0
     */
    void open(const std::vector<MenuItemDescription>& items, const Rect& anchor, const Rect& bounds, const Theme& theme, const TextMetrics& metrics,
              double min_width = 0.0);

    //=========================================================================================================
    /**
     * Closes the menu.
     *
     * @since 3.0.0
     */
    void close();

    //=========================================================================================================
    /**
     * @return Whether the menu is open.
     *
     * @since 3.0.0
     */
    bool is_open() const
    {
        return m_open;
    }

    //=========================================================================================================
    /**
     * @return The menu's outline.
     *
     * @since 3.0.0
     */
    const Rect& rect() const
    {
        return m_rect;
    }

    //=========================================================================================================
    /**
     * @return The rectangle of the menu with room for its shadow: the rectangle of the layer it is drawn into.
     *
     * @since 3.0.0
     */
    Rect layer_rect() const;

    //=========================================================================================================
    /**
     * @return The entries.
     *
     * @since 3.0.0
     */
    const std::vector<MenuItemDescription>& items() const
    {
        return m_items;
    }

    //=========================================================================================================
    /**
     * @return Index of the highlighted entry, -1 for none.
     *
     * @since 3.0.0
     */
    int highlighted() const
    {
        return m_highlighted;
    }

    //=========================================================================================================
    /**
     * @return Changes whenever the drawn menu changes.
     *
     * @since 3.0.0
     */
    std::uint64_t revision() const
    {
        return m_revision;
    }

    //=========================================================================================================
    /**
     * Draws the menu into a display list of the size of layer_rect().
     *
     * @param[in] theme     Tokens.
     * @param[in] metrics   Text metrics.
     *
     * @return The display list.
     *
     * @since 3.0.0
     */
    DisplayList draw(const Theme& theme, const TextMetrics& metrics) const;

    //=========================================================================================================
    /**
     * Draws the menu onto a canvas in the coordinates of open()'s rectangles.
     *
     * @param[in] canvas    The canvas.
     * @param[in] theme     Tokens.
     * @param[in] metrics   Text metrics.
     *
     * @since 3.0.0
     */
    void paint(Canvas& canvas, const Theme& theme, const TextMetrics& metrics) const;

    //=========================================================================================================
    /**
     * A pointer event in the coordinates of open()'s rectangles.
     *
     * @param[in] event     The event.
     *
     * @return The id of the chosen command; empty if nothing was chosen. A press outside closes the menu.
     *
     * @since 3.0.0
     */
    std::string handle_pointer(const PointerEvent& event);

    //=========================================================================================================
    /**
     * A key while the menu is open.
     *
     * @param[in] event     The key.
     *
     * @return The id of the chosen command; empty if nothing was chosen.
     *
     * @since 3.0.0
     */
    std::string handle_key(const KeyEvent& event);

private:
    int item_at(Point p) const;
    void move_highlight(int step);
    std::string choose(int index);

    std::vector<MenuItemDescription> m_items;
    std::vector<Rect> m_itemRects;
    Rect m_rect;
    bool m_open = false;
    int m_highlighted = -1;
    std::uint64_t m_revision = 0;
};

} // namespace mne::viz

#endif // VIZ_POPUP_MENU_H
